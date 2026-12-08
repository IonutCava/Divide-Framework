// Copyright (c) 2026 DIVIDE-Studio
// Copyright (c) 2009-2026 Ionut Cava

#include "Headers/glShader.h"
#include "Headers/glShaderProgram.h"

#include "Platform/File/Headers/FileManagement.h"
#include "Platform/Video/Headers/GFXDevice.h"
#include "Platform/Video/RenderBackend/OpenGL/Headers/glResources.h"
#include "Platform/Video/RenderBackend/OpenGL/Headers/GLWrapper.h"

#include "Core/Headers/Configuration.h"
#include "Core/Headers/PlatformContext.h"
#include "Core/Time/Headers/ApplicationTimer.h"
#include "Core/Time/Headers/ProfileTimer.h"

#include "Utility/Headers/Localization.h"

namespace Divide {

namespace
{
    size_t g_validationBufferMaxSize = 4096 * 16;

    FORCE_INLINE gl46core::UseProgramStageMask GetStageMask(const ShaderType type) noexcept
    {
        switch (type)
        {
            case ShaderType::VERTEX:            return gl46core::UseProgramStageMask::GL_VERTEX_SHADER_BIT;
            case ShaderType::TESSELLATION_CTRL: return gl46core::UseProgramStageMask::GL_TESS_CONTROL_SHADER_BIT;
            case ShaderType::TESSELLATION_EVAL: return gl46core::UseProgramStageMask::GL_TESS_EVALUATION_SHADER_BIT;
            case ShaderType::GEOMETRY:          return gl46core::UseProgramStageMask::GL_GEOMETRY_SHADER_BIT;
            case ShaderType::FRAGMENT:          return gl46core::UseProgramStageMask::GL_FRAGMENT_SHADER_BIT;
            case ShaderType::COMPUTE:           return gl46core::UseProgramStageMask::GL_COMPUTE_SHADER_BIT;
            case ShaderType::MESH:              return gl46core::UseProgramStageMask::GL_MESH_SHADER_BIT_EXT;
            case ShaderType::TASK:              return gl46core::UseProgramStageMask::GL_TASK_SHADER_BIT_EXT;
            default:
            case ShaderType::COUNT:             break;
        }

        return gl46core::UseProgramStageMask::GL_NONE_BIT;
    }

    struct TimingData
    {
        U64 _totalTime{ 0u };
        U64 _linkTime{ 0u };
        U64 _linkLogRetrievalTime{ 0u };
        std::array<U64, to_base(ShaderType::COUNT)> _stageCompileTime{};
        std::array<U64, to_base(ShaderType::COUNT)> _stageCompileLogRetrievalTime{};
    };

    /// Zero until the first upload queries the driver, and for drivers without program binary support
    U64 s_driverHash = 0u;
    bool s_driverQueried = false;

    /// Render thread only: needs the current context
    [[nodiscard]] U64 ProgramBinaryDriverHash()
    {
        if ( !s_driverQueried )
        {
            s_driverQueried = true;

            gl46core::GLint formatCount = 0;
            gl46core::glGetIntegerv( gl46core::GL_NUM_PROGRAM_BINARY_FORMATS, &formatCount );
            if ( formatCount > 0 )
            {
                U64 hash = val_64_const;
                for ( const gl46core::GLenum name : { gl46core::GL_VENDOR, gl46core::GL_RENDERER, gl46core::GL_VERSION } )
                {
                    const char* value = reinterpret_cast<const char*>( gl46core::glGetString( name ) );
                    hash = ShaderCache::CombineFingerprint( hash, ShaderCache::HashSourceText( value != nullptr ? value : "" ) );
                }
                // Zero means "unsupported"
                s_driverHash = std::max<U64>( hash, 1u );
            }
        }

        return s_driverHash;
    }

    [[nodiscard]] string ProgramBinaryFileName( const U64 shaderNameHash )
    {
        return Util::StringFormat( "{:016x}.glbin", shaderNameHash );
    }

    [[nodiscard]] U64 ElapsedUS( const D64 startUS ) noexcept
    {
        return to_U64( std::max( Time::App::ElapsedMicroseconds() - startUS, 0. ) );
    }
}

glShader::glShader(GFXDevice& context, const std::string_view name, const U32 generation)
    : ShaderModule(context, name, generation)
{
}

glShader::~glShader()
{
    if (_handle != GL_NULL_HANDLE)
    {
        Console::d_printfn(LOCALE_STR("SHADER_DELETE"), name().c_str());
        DIVIDE_EXPECTED_CALL( GL_API::DeleteShaderPrograms(1, &_handle) );
    }
}

bool glShader::restoreProgramBinary()
{
    const vector<Byte> file = MOV(_programBinary);
    const U64 driverHash = ProgramBinaryDriverHash();
    if (_binaryKey == 0u || driverHash == 0u || file.empty())
    {
        return false;
    }

    U32 format = 0u;
    const std::span<const Byte> payload = ShaderCache::ValidateBinary(file, driverHash, _binaryKey, format);
    if (!payload.empty())
    {
        gl46core::glProgramBinary(_handle, static_cast<gl46core::GLenum>(format), payload.data(), to_I32(payload.size()));

        gl46core::GLboolean linkStatus = gl46core::GL_FALSE;
        gl46core::glGetProgramiv(_handle, gl46core::GL_LINK_STATUS, &linkStatus);
        if (linkStatus != gl46core::GL_FALSE)
        {
            return true;
        }
    }

    ShaderCache::GetStats()._binaryRejected.fetch_add(1u, std::memory_order_relaxed);
    return false;
}

void glShader::saveProgramBinary() const
{
    gl46core::GLint binaryLength = 0;
    gl46core::glGetProgramiv(_handle, gl46core::GL_PROGRAM_BINARY_LENGTH, &binaryLength);
    if (binaryLength <= 0)
    {
        return;
    }

    vector<Byte> payload(to_size(binaryLength));
    gl46core::GLenum format{};
    gl46core::GLsizei writtenLength = 0;
    gl46core::glGetProgramBinary(_handle, binaryLength, &writtenLength, &format, payload.data());
    if (writtenLength <= 0)
    {
        return;
    }
    payload.resize(to_size(writtenLength));

    ShaderCache::WriteBinaryAsync(_context.context(), ShaderCache::BinaryDirectory(), ProgramBinaryFileName(_ID(_name.c_str())),
                                  ProgramBinaryDriverHash(), _binaryKey, to_base(format), MOV(payload));
}

ShaderResult glShader::uploadToGPU(const Configuration& config)
{
    if (!_valid)
    {
        PROFILE_SCOPE( "OpenGL shader upload", Profiler::Category::Graphics );

        const auto getTimerAndReset = [](Time::ProfileTimer& timer)
        {
            timer.stop();
            const U64 ret = timer.get();
            timer.reset();
            return ret;
        };

        TimingData timingData{};

        Time::ProfileTimer timers[2];

        Console::d_printfn(LOCALE_STR("GLSL_LOAD_PROGRAM"), _name.c_str(), getGUID());

        if constexpr(Config::ENABLE_GPU_VALIDATION)
        {
            timers[0].start();
        }

        if (_handle != GL_NULL_HANDLE)
        {
            DIVIDE_EXPECTED_CALL( GL_API::DeleteShaderPrograms(1, &_handle) );
        }

        const bool useProgramBinary = _binaryKey != 0u && ProgramBinaryDriverHash() != 0u;

        _handle = gl46core::glCreateProgram();
        gl46core::glProgramParameteri(_handle, gl46core::GL_PROGRAM_BINARY_RETRIEVABLE_HINT, gl46core::GL_FALSE);
        gl46core::glProgramParameteri(_handle, gl46core::GL_PROGRAM_SEPARABLE,               gl46core::GL_TRUE);

        if (_handle == 0u || _handle == GL_NULL_HANDLE)
        {
            Console::errorfn(LOCALE_STR("ERROR_GLSL_CREATE_PROGRAM"), _name.c_str());
            _valid = false;
            return ShaderResult::Failed;
        }

        const D64 binaryStartUS = Time::App::ElapsedMicroseconds();
        const bool restoredFromBinary = restoreProgramBinary();
        if (restoredFromBinary)
        {
            DIVIDE_ASSERT(!_linked);
            _linked = true;
        }
        else if (useProgramBinary)
        {
            // Only a program that is about to be compiled from source needs to keep its binary retrievable
            gl46core::glProgramParameteri(_handle, gl46core::GL_PROGRAM_BINARY_RETRIEVABLE_HINT, gl46core::GL_TRUE);
        }

        bool shouldLink = false;

        std::array<bool, to_base(ShaderType::COUNT)> stageUsed = {};
        for (ShaderProgram::LoadData& data : _loadData)
        {
            if (data._type == ShaderType::COUNT)
            {
                // stage not specified from the current file. Skip.
                continue;
            }

            DIVIDE_ASSERT(!data._compiled);

            stageUsed[to_base(data._type)] = true;
            if (restoredFromBinary)
            {
                data._compiled = true;
                continue;
            }

            if constexpr(Config::ENABLE_GPU_VALIDATION)
            {
                timers[1].start();
            }

            gl46core::GLuint shader = GL_NULL_HANDLE;
            DIVIDE_GPU_ASSERT( !data._sourceCodeGLSL.empty() || !data._sourceCodeSpirV.empty() );

            shader = gl46core::glCreateShader(GLUtil::glShaderStageTable[to_base(data._type)]);
            DIVIDE_GPU_ASSERT( shader != 0u && shader != GL_NULL_HANDLE );

            static I8 s_spirvSupportState = -1;
            const auto SupportsSPIRVForGL = [&]()
            {
                if ( s_spirvSupportState >= 0 )
                {
                    return s_spirvSupportState == 1;
                }

                gl46core::GLint formatCount = 0;
                gl46core::glGetIntegerv( gl46core::GL_NUM_SHADER_BINARY_FORMATS, &formatCount );
                bool supported = false;
                if ( formatCount > 0 )
                {
                    vector<gl46core::GLint> formats( formatCount, 0 );
                    gl46core::glGetIntegerv( gl46core::GL_SHADER_BINARY_FORMATS, formats.data() );
                    for ( const gl46core::GLint format : formats )
                    {
                        if ( format == to_I32( gl46core::GL_SHADER_BINARY_FORMAT_SPIR_V ) )
                        {
                            supported = true;
                            break;
                        }
                    }
                }

                s_spirvSupportState = supported ? 1 : 0;
                return supported;
            };

            _usingSPIRV = config.debug.renderer.useSPIRVForOpenGL &&
                                            !data._sourceCodeSpirV.empty() &&
                                            SupportsSPIRVForGL();
            if ( config.debug.renderer.useSPIRVForOpenGL &&
                 !data._sourceCodeSpirV.empty() &&
                 !_usingSPIRV)
            {
                static bool s_reportedSPIRVFallback = false;
                if ( !s_reportedSPIRVFallback )
                {
                    s_reportedSPIRVFallback = true;
                    Console::warnfn( "OpenGL SPIR-V path requested for shader [{}] but GL_ARB_gl_spirv is not available. Falling back to GLSL source compilation.", _name.c_str() );
                }
            }

            if (_usingSPIRV)
            {
                gl46core::glShaderBinary(
                    1,
                    &shader,
                    gl46core::GL_SHADER_BINARY_FORMAT_SPIR_V,
                    data._sourceCodeSpirV.data(),
                    (gl46core::GLsizei)(data._sourceCodeSpirV.size() * sizeof(SpvWord))
                );
                gl46core::glSpecializeShader(
                    shader,
                    "main",
                    0,
                    nullptr,
                    nullptr
                );
            }
            else
            {
                const char* src = data._sourceCodeGLSL.c_str();
                gl46core::glShaderSource(
                    shader,
                    1u,
                    &src,
                    nullptr
                );
                gl46core::glCompileShader(
                    shader
                );
            }

            if constexpr(Config::ENABLE_GPU_VALIDATION)
            {
                timingData._stageCompileTime[to_base(data._type)] += getTimerAndReset(timers[1]);
                timers[1].start();
            }

            if (shader != GL_NULL_HANDLE)
            {
                gl46core::GLboolean compiled = 0;
                gl46core::glGetShaderiv(shader, gl46core::GL_COMPILE_STATUS, &compiled);
                if (compiled == gl46core::GL_FALSE)
                {
                    // error
                    gl46core::GLint logSize = 0;
                    gl46core::glGetShaderiv(shader, gl46core::GL_INFO_LOG_LENGTH, &logSize);
                    string validationBuffer;
                    validationBuffer.resize(to_size(logSize) );

                    gl46core::glGetShaderInfoLog(shader, logSize, &logSize, &validationBuffer[0]);
                    if (validationBuffer.size() > g_validationBufferMaxSize)
                    {
                        // On some systems, the program's disassembly is printed, and that can get quite large
                        validationBuffer.resize(std::strlen(LOCALE_STR("ERROR_GLSL_COMPILE")) * 2 + g_validationBufferMaxSize);
                        // Use the simple "truncate and inform user" system (a.k.a. add dots and delete the rest)
                        validationBuffer.append(" ... ");
                    }

                    Console::errorfn(LOCALE_STR("ERROR_GLSL_COMPILE"), _name.c_str(), shader, Names::shaderTypes[to_base(data._type)], validationBuffer.c_str());

                    gl46core::glDeleteShader(shader);
                }
                else
                {
                    _shaderIDs.push_back(shader);
                    gl46core::glAttachShader(_handle, shader);
                    shouldLink = true;
                    data._compiled = true;
                }
            }

            if constexpr(Config::ENABLE_GPU_VALIDATION)
            {
                timingData._stageCompileLogRetrievalTime[to_base(data._type)] += getTimerAndReset(timers[1]);
            }
        }

        if constexpr(Config::ENABLE_GPU_VALIDATION)
        {
            timers[1].start();
        }

        if (shouldLink)
        {
            DIVIDE_ASSERT(!_linked);
            gl46core::glLinkProgram(_handle);
            _linked = true;
        }

        if constexpr(Config::ENABLE_GPU_VALIDATION)
        {
            timingData._linkTime = getTimerAndReset(timers[1]);
            timers[1].start();
        }

        // And check the result
        gl46core::GLboolean linkStatus = gl46core::GL_FALSE;
        gl46core::glGetProgramiv(_handle, gl46core::GL_LINK_STATUS, &linkStatus);

        // If linking failed, show an error, else print the result in debug builds.
        if (linkStatus == gl46core::GL_FALSE)
        {
            gl46core::GLint logSize = 0;
            gl46core::glGetProgramiv(_handle, gl46core::GL_INFO_LOG_LENGTH, &logSize);
            string validationBuffer;
            validationBuffer.resize(to_size(logSize));

            gl46core::glGetProgramInfoLog(_handle, logSize, nullptr, &validationBuffer[0]);
            if (validationBuffer.size() > g_validationBufferMaxSize)
            {
                // On some systems, the program's disassembly is printed, and that can get quite large
                validationBuffer.resize(std::strlen(LOCALE_STR("GLSL_LINK_PROGRAM_LOG")) + g_validationBufferMaxSize);
                // Use the simple "truncate and inform user" system (a.k.a. add dots and delete the rest)
                validationBuffer.append(" ... ");
            }

            Console::errorfn(LOCALE_STR("GLSL_LINK_PROGRAM_LOG"), _name.c_str(), validationBuffer.c_str(), getGUID());
            glShaderProgram::Idle(_context.context());
        }
        else
        {
            if constexpr(Config::ENABLE_GPU_VALIDATION)
            {
                Console::printfn(LOCALE_STR("GLSL_LINK_PROGRAM_LOG_OK"), _name.c_str(), "[OK]", getGUID(), _handle);
                GLUtil::SetObjectLabel( gl46core::GL_PROGRAM, _handle,
                                        std::string_view{ _name.c_str(), _name.size() } );
            }
            _valid = true;
            _loadData = {};

            if (useProgramBinary)
            {
                ShaderCache::Stats& stats = ShaderCache::GetStats();
                if (restoredFromBinary)
                {
                    stats._binaryHits.fetch_add(1u, std::memory_order_relaxed);
                    stats._binaryHitUS.fetch_add(ElapsedUS(binaryStartUS), std::memory_order_relaxed);
                }
                else
                {
                    saveProgramBinary();
                    stats._binaryMisses.fetch_add(1u, std::memory_order_relaxed);
                    stats._binaryMissUS.fetch_add(ElapsedUS(binaryStartUS), std::memory_order_relaxed);
                }
            }
        }

        if constexpr(Config::ENABLE_GPU_VALIDATION)
        {
            timingData._linkLogRetrievalTime = getTimerAndReset(timers[1]);
            timingData._totalTime = getTimerAndReset(timers[0]);
        }

        U8 hotspotIndex = 0u;
        U64 maxHotspotTimer = 0u;
        string perStageTiming = "";
        for (U8 i = 0u; i < to_base(ShaderType::COUNT); ++i)
        {
            if (!stageUsed[i])
            {
                continue;
            }

            perStageTiming.append(Util::StringFormat("---- [ {} ] - [{:5.5f} ms] - [{:5.5f}  ms]\n",
                                                     Names::shaderTypes[i],
                                                     Time::MicrosecondsToMilliseconds<F32>(timingData._stageCompileTime[i]),
                                                     Time::MicrosecondsToMilliseconds<F32>(timingData._stageCompileLogRetrievalTime[i])));
            if (timingData._stageCompileTime[i] > maxHotspotTimer)
            {
                maxHotspotTimer = timingData._stageCompileTime[i];
                hotspotIndex = i;
            }

            if (timingData._stageCompileLogRetrievalTime[i] > maxHotspotTimer)
            {
                maxHotspotTimer = timingData._stageCompileLogRetrievalTime[i];
                hotspotIndex = i;
            }
        }

        Console::printfn(LOCALE_STR("SHADER_TIMING_INFO"),
                         name().c_str(),
                         _handle,
                         Time::MicrosecondsToMilliseconds<F32>(timingData._totalTime),
                         Time::MicrosecondsToMilliseconds<F32>(timingData._linkTime),
                         Time::MicrosecondsToMilliseconds<F32>(timingData._linkLogRetrievalTime),
                         Names::shaderTypes[hotspotIndex],
                         perStageTiming.c_str());
    }

    return _valid ? ShaderResult::OK : ShaderResult::Failed;
}

bool glShader::load(const ShaderProgram::ShaderLoadData& data, const U64 binaryKey, vector<Byte>&& programBinary)
{
    using namespace Reflection;

    const auto mergePushConstantsState = [](const PushConstantsState a, const PushConstantsState b) noexcept
    {
        if (a == PushConstantsState::USED_BOTH || b == PushConstantsState::USED_BOTH)
        {
            return PushConstantsState::USED_BOTH;
        }

        const bool aSlot1 = a == PushConstantsState::USED_SLOT_1;
        const bool aSlot2 = a == PushConstantsState::USED_SLOT_2;
        const bool bSlot1 = b == PushConstantsState::USED_SLOT_1;
        const bool bSlot2 = b == PushConstantsState::USED_SLOT_2;

        if ((aSlot1 && bSlot2) || (aSlot2 && bSlot1))
        {
            return PushConstantsState::USED_BOTH;
        }

        if (a == PushConstantsState::NOT_CHECKED) return b;
        if (b == PushConstantsState::NOT_CHECKED) return a;
        if (a == PushConstantsState::NOT_USED)    return b;
        if (b == PushConstantsState::NOT_USED)    return a;

        return a;
    };

    _loadData = data;

    _valid = false; _linked = false; 

    if (_handle != GL_NULL_HANDLE)
    {
        DIVIDE_EXPECTED_CALL( GL_API::DeleteShaderPrograms(1, &_handle) );
    }

    _stageMask = gl46core::UseProgramStageMask::GL_NONE_BIT;
    _pushConstantsState = PushConstantsState::NOT_CHECKED;
    _programBinary = MOV(programBinary);
    _binaryKey = binaryKey;
    for (const ShaderProgram::LoadData& it : _loadData)
    {
        if (it._type == ShaderType::COUNT)
        {
            continue;
        }

        DIVIDE_ASSERT(!it._sourceCodeGLSL.empty() || !it._sourceCodeSpirV.empty());
        _stageMask |= GetStageMask(it._type);

        _pushConstantsState = mergePushConstantsState(_pushConstantsState, it._reflectionData._pushConstantsState);

    }

    if (_stageMask == gl46core::UseProgramStageMask::GL_NONE_BIT)
    {
        Console::errorfn(LOCALE_STR("ERROR_GLSL_NOT_FOUND"), name().c_str());
        return false;
    }

    return true;
}

/// Load a shader by name, source code and stage
glShaderEntry glShader::LoadShader(GFXDevice& context,
                                   glShaderProgram* program,
                                   const std::string_view name,
                                   const U32 targetGeneration,
                                   ShaderProgram::ShaderLoadData& data)
{
    glShaderEntry ret
    {
        ._fileHash = _ID( name ),
        ._generation = targetGeneration
    };

    // The cached program binary is read before taking the exclusive lock, so other loaders are not stalled on disk
    U64 binaryKey = 0u;
    vector<Byte> programBinary;
    bool isNewShader = false;
    {
        SharedLock<SharedMutex> r_lock(ShaderModule::s_shaderNameLock);
        const auto it = s_shaderNameMap.find(ret._fileHash);
        isNewShader = it == s_shaderNameMap.cend() || it->second == nullptr || it->second->generation() < ret._generation;
    }
    const Configuration& config = context.context().config();
    if (isNewShader && config.runtime.useOpenGLProgramBinaries)
    {
        binaryKey = ShaderProgram::DriverInputKey(data, config.debug.renderer.useSPIRVForOpenGL);
        if (binaryKey != 0u)
        {
            // A missing file is the cold path: the first upload compiles from source and saves the binary
            const bool cachedBinaryRead = ShaderCache::ReadBinary(ShaderCache::BinaryDirectory(), ProgramBinaryFileName(ret._fileHash), programBinary);
            DIVIDE_UNUSED(cachedBinaryRead);
        }
    }

    {
        // If we loaded the source code successfully, register it
        LockGuard<SharedMutex> w_lock(ShaderModule::s_shaderNameLock);
        auto& shader_ptr = s_shaderNameMap[ret._fileHash];
        if (shader_ptr == nullptr || shader_ptr->generation() < ret._generation )
        {
            shader_ptr.reset( new glShader( context, name, ret._generation ) );

            // At this stage, we have a valid Shader object, so load the source code
            DIVIDE_EXPECTED_CALL( static_cast<glShader*>(shader_ptr.get())->load(data, binaryKey, MOV(programBinary)) );
        } 
        else 
        {
            Console::d_printfn(LOCALE_STR("SHADER_MANAGER_GET_INC"), shader_ptr->name().c_str());
        }

        ret._shader = static_cast<glShader*>(shader_ptr.get());
    }

    ret._shader->registerParent(program);
    return ret;
}

void glShader::onParentValidation()
{
    for (auto& shader : _shaderIDs)
    {
        if (shader != GL_NULL_HANDLE)
        {
            gl46core::glDetachShader(_handle, shader);
            gl46core::glDeleteShader(shader);
        }
    }

    _shaderIDs.clear();
}

void glShader::uploadPushConstants(const PushConstantsStruct& pushConstants)
{
    using namespace Reflection;
    DIVIDE_GPU_ASSERT (_pushConstantsState != PushConstantsState::NOT_CHECKED);
    if ( _pushConstantsState != PushConstantsState::NOT_USED)
    {
        const auto flags = pushConstants.dataFlags();
        if (flags & to_base(PushConstantsStruct::DataFlags::FIRST) && (_pushConstantsState == PushConstantsState::USED_SLOT_1 || _pushConstantsState == PushConstantsState::USED_BOTH))
        {
            gl46core::glProgramUniformMatrix4fv(_handle, ShaderProgram::GL_PUSH_CONSTANTS_LOCATION, 1, gl46core::GL_FALSE, pushConstants.data[0].mat);
        }
        if (flags & to_base(PushConstantsStruct::DataFlags::SECOND) && (_pushConstantsState == PushConstantsState::USED_SLOT_2 || _pushConstantsState == PushConstantsState::USED_BOTH))
        {
            gl46core::glProgramUniformMatrix4fv(_handle, ShaderProgram::GL_PUSH_CONSTANTS_LOCATION + 1, 1, gl46core::GL_FALSE, pushConstants.data[1].mat);
        }
    }
}
} // namespace Divide
