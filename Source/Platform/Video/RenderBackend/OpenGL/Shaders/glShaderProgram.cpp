// Copyright (c) 2026 DIVIDE-Studio
// Copyright (c) 2009-2026 Ionut Cava

#include "Headers/glShaderProgram.h"
#include "Headers/glShader.h"

#include "Core/Headers/PlatformContext.h"
#include "Core/Resources/Headers/ResourceCache.h"
#include "Platform/Headers/PlatformRuntime.h"
#include "Platform/Video/Headers/GFXDevice.h"
#include "Platform/Video/RenderBackend/OpenGL/Headers/GLWrapper.h"
#include "Utility/Headers/Localization.h"

namespace Divide {

namespace
{
    constexpr size_t g_validationBufferMaxSize = 64 * 1024;
    NO_DESTROY moodycamel::BlockingConcurrentQueue<ValidationEntry> g_sValidationQueue;

    // Queue generation-checked handles so unloading a material can retire its request.
    NO_DESTROY moodycamel::ConcurrentQueue<Handle<ShaderProgram>> g_prelinks;
    NO_DESTROY fixed_vector<Handle<ShaderProgram>, Config::Shaders::MAX_ACTIVE_GL_PRELINKS> g_activePrelinks;

    SharedMutex      g_deletionSetLock;
    NO_DESTROY eastl::set<gl46core::GLuint> g_deletionSet;
}

ShaderResult glShaderProgram::requestPrelink( const Handle<ShaderProgram> handle )
{
    ShaderResult expected = ShaderResult::COUNT;
    if ( _prelink.compare_exchange_strong( expected, ShaderResult::PENDING ) )
    {
        if ( !g_prelinks.enqueue( handle ) )
        {
            _prelink.store( ShaderResult::Failed );
            return ShaderResult::Failed;
        }
        return ShaderResult::PENDING;
    }
    return expected;
}

void glShaderProgram::ClearPrelinks()
{
    g_activePrelinks.clear();
    Handle<ShaderProgram> handle{};
    while ( g_prelinks.try_dequeue( handle ) )
    {
    }
}

void glShaderProgram::AdvancePrelinks( const Configuration& config, const bool parallel )
{
    // Fill the free slots. Never poll on a worker or spin waiting for the driver.
    Handle<ShaderProgram> next{};
    while ( g_activePrelinks.size() < Config::Shaders::MAX_ACTIVE_GL_PRELINKS && g_prelinks.try_dequeue( next ) )
    {
        g_activePrelinks.push_back( next );
    }
    // A source compile runs on this thread, so a frame starts at most one, with or without parallel compile.
    // Binary restores, completion polls and stages the early compile queue already submitted do not count.
    // Once a frame has compiled, other new uploads wait.
    bool submitted = false;
    const auto isFinished = [&config, parallel, &submitted]( const Handle<ShaderProgram> handle )
    {
        if ( ResourceCache::Inspect( handle )._state != ResourceState::RES_LOADED )
        {
            // A reload resets the request too, but a dropped entry must not leave its material waiting.
            auto* const dropped = static_cast<glShaderProgram*>( Get( handle ) );
            if ( dropped != nullptr )
            {
                ShaderResult expected = ShaderResult::PENDING;
                dropped->_prelink.compare_exchange_strong( expected, ShaderResult::COUNT );
            }
            return true;
        }
        auto* const program = static_cast<glShaderProgram*>( Get( handle ) );
        if ( program == nullptr || program->_prelink.load() != ShaderResult::PENDING )
        {
            return true;
        }
        for ( const glShaderEntry& stage : program->_shaderStage )
        {
            const bool needsUpload = stage._shader->needsUpload();
            if ( needsUpload && submitted )
            {
                return false;
            }
            bool               compiled = false;
            const ShaderResult result   = stage._shader->advancePrelink( config, parallel, compiled );

            submitted = submitted || compiled;
            if ( result == ShaderResult::PENDING )
            {
                return false;
            }
            if ( result == ShaderResult::Failed )
            {
                program->_prelink.store( result );
                return true;
            }
        }
        program->_prelink.store( ShaderResult::OK );
        return true;
    };
    const auto end = eastl::remove_if( g_activePrelinks.begin(), g_activePrelinks.end(), isFinished );
    g_activePrelinks.erase( end, g_activePrelinks.end() );
}

void glShaderProgram::Idle( [[maybe_unused]] PlatformContext& platformContext )
{
    NO_DESTROY thread_local ValidationEntry s_validationOutputCache;

    PROFILE_SCOPE_AUTO( Profiler::Category::Graphics );

    if (!g_sValidationQueue.try_dequeue(s_validationOutputCache))
    {
        return;
    }
    {
        SharedLock<SharedMutex> w_lock(g_deletionSetLock);
        if (g_deletionSet.find(s_validationOutputCache._handle) != std::cend(g_deletionSet))
        {
            return;
        }
    }

    DIVIDE_ASSERT(s_validationOutputCache._handle != GL_NULL_HANDLE);
    
    gl46core::glValidateProgramPipeline(s_validationOutputCache._handle);

    gl46core::GLint status = 1;
    if (s_validationOutputCache._stageMask != gl46core::UseProgramStageMask::GL_COMPUTE_SHADER_BIT)
    {
        gl46core::glGetProgramPipelineiv(s_validationOutputCache._handle, gl46core::GL_VALIDATE_STATUS, &status);
    }

    // we print errors in debug and in release, but everything else only in debug
    // the validation log is only retrieved if we request it. (i.e. in release,
    // if the shader is validated, it isn't retrieved)
    if (status == 0)
    {
        gl46core::GLint length = 0;
        gl46core::glGetProgramPipelineiv(s_validationOutputCache._handle, gl46core::GL_INFO_LOG_LENGTH, &length);
        if (length > 1)
        {
            string validationBuffer;
            validationBuffer.resize(length);
            gl46core::glGetProgramPipelineInfoLog(s_validationOutputCache._handle, length, nullptr, &validationBuffer[0]);

            // To avoid overflowing the output buffers (both CEGUI and Console), limit the maximum output size
            if (validationBuffer.size() > g_validationBufferMaxSize)
            {
                // On some systems, the program's disassembly is printed, and that can get quite large
                validationBuffer.resize(std::strlen(LOCALE_STR("GLSL_LINK_PROGRAM_LOG")) + g_validationBufferMaxSize);
                // Use the simple "truncate and inform user" system (a.k.a. add dots and delete the rest)
                validationBuffer.append(" ... ");
            }
            Console::errorfn(LOCALE_STR("GLSL_VALIDATING_PROGRAM"), s_validationOutputCache._handle, s_validationOutputCache._name.c_str(), validationBuffer.c_str());
        }
        else
        {
            Console::errorfn(LOCALE_STR("GLSL_VALIDATING_PROGRAM"), s_validationOutputCache._handle, s_validationOutputCache._name.c_str(), "[ Couldn't retrieve info log! ]");
        }
    }
    else
    {
        Console::d_printfn(LOCALE_STR("GLSL_VALIDATING_PROGRAM"), s_validationOutputCache._handle, s_validationOutputCache._name.c_str(), "[ OK! ]");
    }
}

glShaderProgram::glShaderProgram( PlatformContext& context, const ResourceDescriptor<ShaderProgram>& descriptor )
    : ShaderProgram(context, descriptor)
{
}

glShaderProgram::~glShaderProgram()
{
}

bool glShaderProgram::unload() 
{
    if (_glHandle != GL_NULL_HANDLE)
    {
        {
            LockGuard<SharedMutex> w_lock(g_deletionSetLock);
            g_deletionSet.insert(_glHandle);
        }

        if (GL_API::GetStateTracker()._activeShaderPipelineHandle == _glHandle)
        {
            DIVIDE_EXPECTED_CALL(GL_API::GetStateTracker().setActiveShaderPipeline(0u) != GLStateTracker::BindResult::FAILED);
        }

        gl46core::glDeleteProgramPipelines(1, &_glHandle);
        _glHandle = GL_NULL_HANDLE;
    }

    for ( glShaderEntry& shader : _shaderStage )
    {
        shader._shader->deregisterParent( this );
    }

    _shaderStage.clear();

     return ShaderProgram::unload();
}

void glShaderProgram::processValidation()
{
    PROFILE_SCOPE_AUTO( Profiler::Category::Graphics );

    if (!_validationQueued)
    {
        return;
    }

    _validationQueued = false;

    gl46core::UseProgramStageMask stageMask = gl46core::UseProgramStageMask::GL_NONE_BIT;
    for ( glShaderEntry& shader : _shaderStage)
    {
        if (!shader._shader->valid())
        {
            continue;
        }

        shader._shader->onParentValidation();
        stageMask |= shader._shader->stageMask();
    }

    if constexpr(Config::ENABLE_GPU_VALIDATION)
    {
        g_sValidationQueue.enqueue({ resourceName(), _glHandle, stageMask});
    }
}

ShaderResult glShaderProgram::validatePreBind(const Configuration& config, const bool rebind)
{
    PROFILE_SCOPE_AUTO( Profiler::Category::Graphics );
    ShaderResult ret = ShaderProgram::validatePreBind(config, rebind);
    if ( ret == ShaderResult::OK)
    {
        if (!_stagesBound && rebind)
        {
            DIVIDE_ASSERT(getState() == ResourceState::RES_LOADED);
            if (_glHandle == GL_NULL_HANDLE)
            {
                gl46core::glCreateProgramPipelines(1, &_glHandle);
                if constexpr(Config::ENABLE_GPU_VALIDATION)
                {
                    GLUtil::SetObjectLabel( gl46core::GL_PROGRAM_PIPELINE, _glHandle, resourceName().c_str() );
                }
                // We can reuse previous handles
                LockGuard<SharedMutex> w_lock(g_deletionSetLock);
                g_deletionSet.erase(_glHandle);
            }

            if (rebind)
            {
                DIVIDE_ASSERT(_glHandle != GL_NULL_HANDLE);

                _complete = true;
                for ( const glShaderEntry& shader : _shaderStage )
                {
                    ret = shader._shader->uploadToGPU( config );
                    if ( ret != ShaderResult::OK )
                    {
                        // A transient failure must retry attachment on the next bind.
                        return ret;
                    }
                    const glShader::StageCoverage& coverage = shader._shader->_coverage;
                    if ( !coverage.complete() )
                    {
                        // A reload must detach any previous executable for the missing stages.
                        gl46core::glUseProgramStages( _glHandle, coverage._missing, 0u );
                        _complete = false;
                    }
                    gl46core::glUseProgramStages( _glHandle, coverage._linked, shader._shader->handle() );
                }

                _validationQueued = true;
                _stagesBound      = true;
            }
        }
    }

    return ret;
}

bool glShaderProgram::loadInternal(hashMap<U64, PerFileShaderData>& fileData, const bool overwrite )
{
    PROFILE_SCOPE_AUTO( Profiler::Category::Graphics );

    if (ShaderProgram::loadInternal(fileData, overwrite))
    {
        _prelink.store( ShaderResult::COUNT );
        _stagesBound = false;
        _complete    = false;

        for (auto& [fileHash, loadDataPerFile] : fileData)
        {
            DIVIDE_ASSERT(!loadDataPerFile._modules.empty());

            bool found = false;
            U32 targetGeneration = 0u;
            for ( glShaderEntry& stage : _shaderStage )
            {
                if ( stage._fileHash == _ID ( loadDataPerFile._programName.c_str()) )
                {
                    targetGeneration = overwrite ? stage._generation + 1u : stage._generation;
                    stage = glShader::LoadShader( _context, this, loadDataPerFile._programName.c_str(), targetGeneration, loadDataPerFile._loadData );
                    found = true;
                    break;
                }
            }
            if (!found )
            {
                _shaderStage.push_back( glShader::LoadShader(_context, this, loadDataPerFile._programName.c_str(), targetGeneration, loadDataPerFile._loadData) );
            }
        }

        return !_shaderStage.empty();
    }

    return false;
}

ShaderResult glShaderProgram::bind()
{
    PROFILE_SCOPE_AUTO( Profiler::Category::Graphics );

    const ShaderResult ret = validatePreBind(_context.context().config(), true);
    if (ret != ShaderResult::OK)
    {
        return ret;
    }

    if (GL_API::GetStateTracker().setActiveShaderPipeline(_glHandle) == GLStateTracker::BindResult::JUST_BOUND)
    {
        // All of this needs to be run on an actual bind operation. If we are already bound, we assume we did all this
        processValidation();
    }

    return ShaderResult::OK;
}

void glShaderProgram::uploadPushConstants(const PushConstantsStruct& pushConstants)
{
    DIVIDE_GPU_ASSERT(pushConstants.dataFlags() != PushConstantsStruct::DataFlags::COUNT);
    if (pushConstants.dataFlags() == PushConstantsStruct::DataFlags::NONE)
    {
        return;
    }

    for ( glShaderEntry& shader : _shaderStage)
    {
        if (!shader._shader->valid())
        {
            continue;
        }

        shader._shader->uploadPushConstants(pushConstants);
    }
}
};
