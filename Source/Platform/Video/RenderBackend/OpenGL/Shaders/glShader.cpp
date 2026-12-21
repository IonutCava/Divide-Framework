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
#include "Core/Memory/Headers/FrameArena.h"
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

    /// A stage set loaded from source, waiting for the render thread to hand it to the driver
    struct EarlyCompile
    {
        U64 _fileHash{ 0u };
        U32 _generation{ 0u };
        I64 _moduleGUID{ 0 };
    };

    /// Fixed-capacity ring so queueing loaded programs never heap-allocates; overflow entries compile lazily on first bind
    struct EarlyCompileQueue
    {
        Mutex _lock;
        std::array<EarlyCompile, Config::OpenGL::EARLY_COMPILE_QUEUE_CAPACITY> _entries{};
        size_t _head{ 0u };
        size_t _tail{ 0u };
        size_t _count{ 0u };

        void enqueue( const EarlyCompile& entry ) noexcept
        {
            LockGuard<Mutex> lock( _lock );
            if ( _count == Config::OpenGL::EARLY_COMPILE_QUEUE_CAPACITY )
            {
                return;
            }
            _entries[_tail] = entry;
            _tail           = ( _tail + 1u ) % Config::OpenGL::EARLY_COMPILE_QUEUE_CAPACITY;
            ++_count;
        }

        [[nodiscard]] bool tryDequeue( EarlyCompile& entryOut ) noexcept
        {
            LockGuard<Mutex> lock( _lock );
            if ( _count == 0u )
            {
                return false;
            }
            entryOut = _entries[_head];
            _head    = ( _head + 1u ) % Config::OpenGL::EARLY_COMPILE_QUEUE_CAPACITY;
            --_count;
            return true;
        }

        void clear() noexcept
        {
            LockGuard<Mutex> lock( _lock );
            _head  = 0u;
            _tail  = 0u;
            _count = 0u;
        }
    };

    EarlyCompileQueue g_earlyCompiles;
    std::atomic_bool  g_earlyCompilesEnabled{ false };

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

    GLSPIRVSupport s_spirvSupport = GLSPIRVSupport::NONE;

    constexpr std::array<U8, 4> g_spirvProbePlanarTexel{ 64u, 128u, 192u, 255u };
    constexpr std::array<U8, 4> g_spirvProbeLayeredTexel{ 255u, 192u, 128u, 64u };

    // Embedded so the probe does not depend on glslang being initialised. Regenerate with
    // "glslangValidator -G --target-env opengl" followed by "spirv-opt --strip-debug" from:
    //
    //   #version 460
    //   layout(local_size_x = 1) in;
    //   layout(binding = 0) uniform sampler2D texPlanar;
    //   layout(binding = 1) uniform sampler2DArray texLayered;
    //   layout(binding = 0, rgba8) uniform writeonly image2D result;
    //   void main()
    //   {
    //       imageStore(result, ivec2(0, 0), texelFetch(texPlanar, ivec2(0), 0));
    //       imageStore(result, ivec2(1, 0), texelFetch(texLayered, ivec3(0), 0));
    //   }
    constexpr SpvWord g_spirvProbeCompute[] =
    {
        0x07230203u, 0x00010000u, 0x0008000Bu, 0x00000027u, 0x00000000u, 0x00020011u, 0x00000001u, 0x0006000Bu,
        0x00000001u, 0x4C534C47u, 0x6474732Eu, 0x3035342Eu, 0x00000000u, 0x0003000Eu, 0x00000000u, 0x00000001u,
        0x0005000Fu, 0x00000005u, 0x00000004u, 0x6E69616Du, 0x00000000u, 0x00060010u, 0x00000004u, 0x00000011u,
        0x00000001u, 0x00000001u, 0x00000001u, 0x00030047u, 0x00000009u, 0x00000019u, 0x00040047u, 0x00000009u,
        0x00000021u, 0x00000000u, 0x00040047u, 0x00000009u, 0x00000022u, 0x00000000u, 0x00040047u, 0x00000012u,
        0x00000021u, 0x00000000u, 0x00040047u, 0x00000012u, 0x00000022u, 0x00000000u, 0x00040047u, 0x0000001Du,
        0x00000021u, 0x00000001u, 0x00040047u, 0x0000001Du, 0x00000022u, 0x00000000u, 0x00040047u, 0x00000026u,
        0x0000000Bu, 0x00000019u, 0x00020013u, 0x00000002u, 0x00030021u, 0x00000003u, 0x00000002u, 0x00030016u,
        0x00000006u, 0x00000020u, 0x00090019u, 0x00000007u, 0x00000006u, 0x00000001u, 0x00000000u, 0x00000000u,
        0x00000000u, 0x00000002u, 0x00000004u, 0x00040020u, 0x00000008u, 0x00000000u, 0x00000007u, 0x0004003Bu,
        0x00000008u, 0x00000009u, 0x00000000u, 0x00040015u, 0x0000000Bu, 0x00000020u, 0x00000001u, 0x00040017u,
        0x0000000Cu, 0x0000000Bu, 0x00000002u, 0x0004002Bu, 0x0000000Bu, 0x0000000Du, 0x00000000u, 0x0005002Cu,
        0x0000000Cu, 0x0000000Eu, 0x0000000Du, 0x0000000Du, 0x00090019u, 0x0000000Fu, 0x00000006u, 0x00000001u,
        0x00000000u, 0x00000000u, 0x00000000u, 0x00000001u, 0x00000000u, 0x0003001Bu, 0x00000010u, 0x0000000Fu,
        0x00040020u, 0x00000011u, 0x00000000u, 0x00000010u, 0x0004003Bu, 0x00000011u, 0x00000012u, 0x00000000u,
        0x00040017u, 0x00000015u, 0x00000006u, 0x00000004u, 0x0004002Bu, 0x0000000Bu, 0x00000018u, 0x00000001u,
        0x0005002Cu, 0x0000000Cu, 0x00000019u, 0x00000018u, 0x0000000Du, 0x00090019u, 0x0000001Au, 0x00000006u,
        0x00000001u, 0x00000000u, 0x00000001u, 0x00000000u, 0x00000001u, 0x00000000u, 0x0003001Bu, 0x0000001Bu,
        0x0000001Au, 0x00040020u, 0x0000001Cu, 0x00000000u, 0x0000001Bu, 0x0004003Bu, 0x0000001Cu, 0x0000001Du,
        0x00000000u, 0x00040017u, 0x0000001Fu, 0x0000000Bu, 0x00000003u, 0x0006002Cu, 0x0000001Fu, 0x00000020u,
        0x0000000Du, 0x0000000Du, 0x0000000Du, 0x00040015u, 0x00000023u, 0x00000020u, 0x00000000u, 0x00040017u,
        0x00000024u, 0x00000023u, 0x00000003u, 0x0004002Bu, 0x00000023u, 0x00000025u, 0x00000001u, 0x0006002Cu,
        0x00000024u, 0x00000026u, 0x00000025u, 0x00000025u, 0x00000025u, 0x00050036u, 0x00000002u, 0x00000004u,
        0x00000000u, 0x00000003u, 0x000200F8u, 0x00000005u, 0x0004003Du, 0x00000007u, 0x0000000Au, 0x00000009u,
        0x0004003Du, 0x00000010u, 0x00000013u, 0x00000012u, 0x00040064u, 0x0000000Fu, 0x00000014u, 0x00000013u,
        0x0007005Fu, 0x00000015u, 0x00000016u, 0x00000014u, 0x0000000Eu, 0x00000002u, 0x0000000Du, 0x00040063u,
        0x0000000Au, 0x0000000Eu, 0x00000016u, 0x0004003Du, 0x00000007u, 0x00000017u, 0x00000009u, 0x0004003Du,
        0x0000001Bu, 0x0000001Eu, 0x0000001Du, 0x00040064u, 0x0000001Au, 0x00000021u, 0x0000001Eu, 0x0007005Fu,
        0x00000015u, 0x00000022u, 0x00000021u, 0x00000020u, 0x00000002u, 0x0000000Du, 0x00040063u, 0x00000017u,
        0x00000019u, 0x00000022u, 0x000100FDu, 0x00010038u,
    };

    [[nodiscard]] bool DriverAdvertisesSPIRV()
    {
        gl46core::GLint formatCount = 0;
        gl46core::glGetIntegerv( gl46core::GL_NUM_SHADER_BINARY_FORMATS, &formatCount );
        if ( formatCount <= 0 )
        {
            return false;
        }

        vector<gl46core::GLint> formats( to_size( formatCount ), 0 );
        gl46core::glGetIntegerv( gl46core::GL_SHADER_BINARY_FORMATS, formats.data() );
        for ( const gl46core::GLint format : formats )
        {
            if ( format == to_I32( gl46core::GL_SHADER_BINARY_FORMAT_SPIR_V ) )
            {
                return true;
            }
        }

        return false;
    }
}

void glShader::ProbeSPIRVSupport()
{
    s_spirvSupport = GLSPIRVSupport::NONE;

    if ( !DriverAdvertisesSPIRV() )
    {
        Console::warnfn( LOCALE_STR( "WARN_GL_SPIRV_NOT_ADVERTISED" ) );
        return;
    }

    const gl46core::GLuint shader = gl46core::glCreateShader( gl46core::GL_COMPUTE_SHADER );
    gl46core::glShaderBinary( 1, &shader, gl46core::GL_SHADER_BINARY_FORMAT_SPIR_V, g_spirvProbeCompute, to_I32( sizeof( g_spirvProbeCompute ) ) );
    gl46core::glSpecializeShader( shader, "main", 0, nullptr, nullptr );

    const gl46core::GLuint program = gl46core::glCreateProgram();
    gl46core::glAttachShader( program, shader );
    gl46core::glLinkProgram( program );
    gl46core::glDetachShader( program, shader );
    gl46core::glDeleteShader( shader );

    gl46core::GLboolean linkStatus = gl46core::GL_FALSE;
    gl46core::glGetProgramiv( program, gl46core::GL_LINK_STATUS, &linkStatus );
    if ( linkStatus == gl46core::GL_FALSE )
    {
        gl46core::glDeleteProgram( program );
        Console::warnfn( LOCALE_STR( "WARN_GL_SPIRV_PROBE_FAILED" ) );
        return;
    }

    enum ProbeTexture : U8
    {
        PLANAR = 0,
        LAYERED,
        RESULT,
        COUNT
    };
    std::array<gl46core::GLuint, ProbeTexture::COUNT> textures{};
    gl46core::glCreateTextures( gl46core::GL_TEXTURE_2D, 1, &textures[PLANAR] );
    gl46core::glTextureStorage2D( textures[PLANAR], 1, gl46core::GL_RGBA8, 1, 1 );
    gl46core::glTextureSubImage2D( textures[PLANAR], 0, 0, 0, 1, 1, gl46core::GL_RGBA, gl46core::GL_UNSIGNED_BYTE, g_spirvProbePlanarTexel.data() );

    gl46core::glCreateTextures( gl46core::GL_TEXTURE_2D_ARRAY, 1, &textures[LAYERED] );
    gl46core::glTextureStorage3D( textures[LAYERED], 1, gl46core::GL_RGBA8, 1, 1, 1 );
    gl46core::glTextureSubImage3D( textures[LAYERED], 0, 0, 0, 0, 1, 1, 1, gl46core::GL_RGBA, gl46core::GL_UNSIGNED_BYTE, g_spirvProbeLayeredTexel.data() );

    gl46core::glCreateTextures( gl46core::GL_TEXTURE_2D, 1, &textures[RESULT] );
    gl46core::glTextureStorage2D( textures[RESULT], 1, gl46core::GL_RGBA8, 2, 1 );
    gl46core::glClearTexImage( textures[RESULT], 0, gl46core::GL_RGBA, gl46core::GL_UNSIGNED_BYTE, nullptr );

    gl46core::glBindTextureUnit( 0u, textures[PLANAR] );
    gl46core::glBindTextureUnit( 1u, textures[LAYERED] );
    gl46core::glBindImageTexture( 0u, textures[RESULT], 0, gl46core::GL_FALSE, 0, gl46core::GL_WRITE_ONLY, gl46core::GL_RGBA8 );
    gl46core::glUseProgram( program );
    gl46core::glDispatchCompute( 1u, 1u, 1u );
    gl46core::glMemoryBarrier( gl46core::GL_TEXTURE_UPDATE_BARRIER_BIT );

    std::array<U8, 8> result{};
    gl46core::glGetTextureImage( textures[RESULT], 0, gl46core::GL_RGBA, gl46core::GL_UNSIGNED_BYTE, to_I32( result.size() ), result.data() );

    gl46core::glUseProgram( 0u );
    gl46core::glBindImageTexture( 0u, 0u, 0, gl46core::GL_FALSE, 0, gl46core::GL_READ_ONLY, gl46core::GL_R8 );
    gl46core::glBindTextureUnit( 0u, 0u );
    gl46core::glBindTextureUnit( 1u, 0u );
    gl46core::glDeleteTextures( to_I32( textures.size() ), textures.data() );
    gl46core::glDeleteProgram( program );

    const bool planarRead  = std::equal( g_spirvProbePlanarTexel.begin(),  g_spirvProbePlanarTexel.end(),  result.begin() );
    const bool layeredRead = std::equal( g_spirvProbeLayeredTexel.begin(), g_spirvProbeLayeredTexel.end(), result.begin() + g_spirvProbePlanarTexel.size() );
    if ( !planarRead )
    {
        Console::warnfn( LOCALE_STR( "WARN_GL_SPIRV_PROBE_FAILED" ) );
    }
    else if ( !layeredRead )
    {
        s_spirvSupport = GLSPIRVSupport::SAMPLER_2D_ONLY;
        Console::warnfn( LOCALE_STR( "WARN_GL_SPIRV_SAMPLER_2D_ONLY" ) );
    }
    else
    {
        s_spirvSupport = GLSPIRVSupport::FULL;
        Console::printfn( LOCALE_STR( "GL_SPIRV_SUPPORT_FULL" ) );
    }
}

GLSPIRVSupport glShader::SPIRVSupport() noexcept
{
    return s_spirvSupport;
}

bool glShader::UsesSPIRVInput( const GLSPIRVSupport support, const bool requested, const ShaderProgram::ShaderLoadData& stages ) noexcept
{
    if ( !requested || support == GLSPIRVSupport::NONE || support == GLSPIRVSupport::COUNT )
    {
        return false;
    }

    bool hasStage = false;
    for ( const ShaderProgram::LoadData& stage : stages )
    {
        if ( stage._type == ShaderType::COUNT )
        {
            continue;
        }

        if ( stage._sourceCodeSpirV.empty() ||
             (support == GLSPIRVSupport::SAMPLER_2D_ONLY && Reflection::SamplesNon2DTexture( stage._reflectionData )) )
        {
            return false;
        }

        hasStage = true;
    }

    return hasStage;
}

glShader::glShader(GFXDevice& context, const std::string_view name, const U32 generation)
    : ShaderModule(context, name, generation)
{
}

glShader::~glShader()
{
    // A program submitted early but never bound still owns its stage objects: deleting the program does not delete them
    for ( const gl46core::GLuint shader : _shaderIDs )
    {
        if ( shader != GL_NULL_HANDLE )
        {
            if ( _handle != GL_NULL_HANDLE )
            {
                gl46core::glDetachShader( _handle, shader );
            }
            gl46core::glDeleteShader( shader );
        }
    }
    _shaderIDs.clear();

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

void glShader::EnableEarlyCompiles( const bool state ) noexcept
{
    g_earlyCompilesEnabled.store( state, std::memory_order_release );
    if ( !state )
    {
        g_earlyCompiles.clear();
    }
}

void glShader::SubmitEarlyCompiles( const Configuration& config, const U64 budgetUS )
{
    if ( !g_earlyCompilesEnabled.load( std::memory_order_acquire ) )
    {
        return;
    }

    PROFILE_SCOPE_AUTO( Profiler::Category::Graphics );

    const D64    startUS = Time::App::ElapsedMicroseconds();
    EarlyCompile entry{};
    while ( Time::App::ElapsedMicroseconds() - startUS < to_D64( budgetUS ) && g_earlyCompiles.tryDequeue( entry ) )
    {
        // The shared lock keeps a reload from replacing the module while it is submitted
        SharedLock<SharedMutex> shaderLock( ShaderModule::s_shaderNameLock );
        const auto it = s_shaderNameMap.find( entry._fileHash );
        if ( it == s_shaderNameMap.cend() ||
             it->second == nullptr ||
             it->second->generation() != entry._generation ||
             it->second->getGUID() != entry._moduleGUID )
        {
            continue;
        }

        DIVIDE_UNUSED( static_cast<glShader*>( it->second.get() )->submitCompile( config ) );
    }
}

namespace
{
    [[nodiscard]] gl46core::GLuint CompileStage( const ShaderProgram::LoadData& data,
                                                const bool usingSPIRV )
    {
        DIVIDE_GPU_ASSERT( !data._sourceCodeGLSL.empty() || !data._sourceCodeSpirV.empty() );
        const gl46core::GLuint shader = gl46core::glCreateShader( GLUtil::glShaderStageTable[to_base( data._type )] );
        DIVIDE_GPU_ASSERT( shader != 0u && shader != GL_NULL_HANDLE );
        if ( usingSPIRV )
        {
            gl46core::glShaderBinary( 1,
                                      &shader,
                                      gl46core::GL_SHADER_BINARY_FORMAT_SPIR_V,
                                      data._sourceCodeSpirV.data(),
                                      to_I32( data._sourceCodeSpirV.size() * sizeof( SpvWord ) ) );
            gl46core::glSpecializeShader( shader, "main", 0u, nullptr, nullptr );
        }
        else
        {
            const char* const source = data._sourceCodeGLSL.c_str();
            gl46core::glShaderSource( shader, 1, &source, nullptr );
            gl46core::glCompileShader( shader );
        }

        return shader;
    }

    template<typename ReadFn, typename ConsumeFn>
    void WithBoundedInfoLog( const gl46core::GLint logSize,
                             const size_t maxLogBytes,
                             ReadFn&& readLog,
                             ConsumeFn&& consume )
    {
        if ( logSize <= 0 )
        {
            consume( "" );
            return;
        }

        static constexpr std::string_view ELLIPSIS = " ... ";
        const size_t requested = to_size( logSize );

        const auto runWithBuffer = [&readLog, &consume]( const std::span<char> buffer,
                                                         const size_t copyBytes,
                                                         const bool truncated )
        {
            gl46core::GLsizei written = 0;
            readLog( to_I32( copyBytes ), &written, buffer.data() );
            const size_t len = std::min( to_size( std::max( written, 0 ) ), copyBytes );
            if ( truncated )
            {
                std::memcpy( buffer.data() + len, ELLIPSIS.data(), ELLIPSIS.size() );
                buffer[len + ELLIPSIS.size()] = '\0';
            }
            else
            {
                buffer[len] = '\0';
            }
            consume( buffer.data() );
        };

        if ( Memory::ThreadFrameArenaAvailable() )
        {
            const bool                truncated   = requested > maxLogBytes;
            const size_t              copyBytes   = std::min( requested, maxLogBytes );
            const size_t              bufferBytes = copyBytes + ( truncated ? ELLIPSIS.size() : 0u ) + 1u;
            Memory::ScopedArenaMarker marker{};
            runWithBuffer( Memory::ThreadFrameArena().allocateArray<char>( bufferBytes ), copyBytes, truncated );
            return;
        }

        std::array<char, 4096> stackBuffer{};
        const size_t           stackCap  = stackBuffer.size() - ELLIPSIS.size() - 1u;
        const bool             truncated = requested > stackCap;
        const size_t           copyBytes = std::min( requested, stackCap );
        runWithBuffer( stackBuffer, copyBytes, truncated );
    }
} // namespace

void glShader::reportCompileFailure( const gl46core::GLuint shader, const ShaderType type ) const
{
    gl46core::GLint logSize = 0;
    gl46core::glGetShaderiv( shader, gl46core::GL_INFO_LOG_LENGTH, &logSize );
    const size_t maxLogBytes = std::strlen( LOCALE_STR( "ERROR_GLSL_COMPILE" ) ) * 2u + g_validationBufferMaxSize;
    WithBoundedInfoLog( logSize,
                        maxLogBytes,
                        [shader]( const gl46core::GLsizei bufSize,
                                  gl46core::GLsizei* writtenOut,
                                  char* destinationOut )
                        {
                            gl46core::glGetShaderInfoLog( shader, bufSize, writtenOut, destinationOut );
                        },
                        [this, shader, type]( const char* logText )
                        {
                            Console::errorfn( LOCALE_STR( "ERROR_GLSL_COMPILE" ),
                                              _name.c_str(),
                                              shader,
                                              Names::shaderTypes[to_base( type )],
                                              logText );
                        } );
}

bool glShader::submitCompile( const Configuration& config )
{
    // A cached binary restores faster than a compile, and needs no help
    if ( _valid || _linked || _compileSubmitted || _uploadFailed || !_programBinary.empty() ||
         _stageMask == gl46core::UseProgramStageMask::GL_NONE_BIT )
    {
        return false;
    }

    PROFILE_SCOPE( "OpenGL shader submit", Profiler::Category::Graphics );

    if ( _handle != GL_NULL_HANDLE )
    {
        DIVIDE_EXPECTED_CALL( GL_API::DeleteShaderPrograms( 1, &_handle ) );
    }

    _handle = gl46core::glCreateProgram();
    if ( _handle == 0u || _handle == GL_NULL_HANDLE )
    {
        // uploadToGPU reports the failure at the first bind
        _handle = GL_NULL_HANDLE;
        return false;
    }

    const bool useProgramBinary = _binaryKey != 0u && ProgramBinaryDriverHash() != 0u;
    gl46core::glProgramParameteri( _handle,
                                   gl46core::GL_PROGRAM_BINARY_RETRIEVABLE_HINT,
                                   useProgramBinary ? gl46core::GL_TRUE : gl46core::GL_FALSE );
    gl46core::glProgramParameteri( _handle, gl46core::GL_PROGRAM_SEPARABLE,               gl46core::GL_TRUE );

    const D64 submitStartUS = Time::App::ElapsedMicroseconds();

    const bool usingSPIRV = UsesSPIRVInput( s_spirvSupport, config.debug.renderer.useSPIRVForOpenGL, _loadData );
    for ( const ShaderProgram::LoadData& data : _loadData )
    {
        if ( data._type == ShaderType::COUNT )
        {
            continue;
        }

        const gl46core::GLuint shader = CompileStage( data, usingSPIRV );
        gl46core::glAttachShader( _handle, shader );
        _shaderIDs.push_back( shader );
    }

    gl46core::glLinkProgram( _handle );
    _linked           = true;
    _compileSubmitted = true;
    _submitStartUS    = submitStartUS;
    _submitDurationUS = Time::App::ElapsedMicroseconds() - submitStartUS;
    return true;
}

bool glShader::needsUpload() const noexcept
{
    return !_valid && !_compileSubmitted && !_uploadFailed;
}

ShaderResult glShader::advancePrelink( const Configuration& config,
                                       const bool           parallel,
                                       bool&                compiledOut )
{
    compiledOut = false;
    if ( _valid )
    {
        return ShaderResult::OK;
    }
    if ( _uploadFailed )
    {
        return ShaderResult::Failed;
    }

    if ( parallel )
    {
        if ( !_compileSubmitted && submitCompile( config ) )
        {
            compiledOut = true;
            return ShaderResult::PENDING;
        }
        if ( _compileSubmitted )
        {
            gl::GLint complete = 0;
            gl::glGetProgramiv( _handle, gl::GL_COMPLETION_STATUS_KHR, &complete );
            if ( complete == 0 )
            {
                return ShaderResult::PENDING;
            }
            if constexpr ( Config::ENABLE_GPU_VALIDATION )
            {
                // The early compile queue may have submitted the stages before the prelink request
                Console::printfn( "OpenGL prelink [{}] driver submission to observed completion: {:.3f} ms, "
                                  "main-thread submission: {:.3f} ms",
                                  name().c_str(),
                                  Time::MicrosecondsToMilliseconds<F32>( ElapsedUS( _submitStartUS ) ),
                                  Time::MicrosecondsToMilliseconds<F32>( to_U64( _submitDurationUS ) ) );
            }
        }
    }

    // Collect a finished submission, restore a cached binary or, without parallel compile, compile here.
    // A cached binary the driver rejects also compiles here, as it does at first bind.
    const ShaderResult result = uploadToGPU( config );

    compiledOut = _uploadCompiled;
    return result;
}

U64 glShader::ProgramBinaryKey( const U64 driverInputKey ) noexcept
{
    // Earlier writers could save a partial link under the full program's input key.
    return driverInputKey == 0u ? 0u : ShaderCache::CombineFingerprint( driverInputKey, _ID( "GL_COMPLETE_STAGES" ) );
}

glShader::StageCoverage glShader::LinkedStages( const ShaderProgram::ShaderLoadData& stages ) noexcept
{
    using namespace Reflection;

    const auto mergePushConstantsState = []( const PushConstantsState a, const PushConstantsState b ) noexcept
    {
        if ( a == PushConstantsState::NOT_CHECKED || a == PushConstantsState::NOT_USED )
        {
            return b == PushConstantsState::NOT_CHECKED ? a : b;
        }
        if ( b == PushConstantsState::NOT_CHECKED || b == PushConstantsState::NOT_USED || a == b )
        {
            return a;
        }
        return PushConstantsState::USED_BOTH;
    };

    StageCoverage coverage{};
    for ( const ShaderProgram::LoadData& stage : stages )
    {
        if ( stage._type != ShaderType::COUNT )
        {
            auto& mask = stage._compiled ? coverage._linked : coverage._missing;
            mask |= GetStageMask( stage._type );
            if ( stage._compiled )
            {
                coverage._pushConstants = mergePushConstantsState( coverage._pushConstants,
                                                                   stage._reflectionData._pushConstantsState );
            }
        }
    }
    return coverage;
}

ShaderResult glShader::uploadToGPU(const Configuration& config)
{
    if (!_valid)
    {
        if ( _uploadFailed )
        {
            return ShaderResult::Failed;
        }
        _uploadCompiled = false;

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

        const bool useProgramBinary = _binaryKey != 0u && ProgramBinaryDriverHash() != 0u;

        // A submitted program has compiled and linked on the driver's threads: only its status is left to read
        const bool submitted = _compileSubmitted;
        _compileSubmitted    = false;

        if ( !submitted )
        {
            if ( _handle != GL_NULL_HANDLE )
            {
                DIVIDE_EXPECTED_CALL( GL_API::DeleteShaderPrograms( 1, &_handle ) );
            }

            _handle = gl46core::glCreateProgram();
            if ( _handle == 0u || _handle == GL_NULL_HANDLE )
            {
                Console::errorfn( LOCALE_STR( "ERROR_GLSL_CREATE_PROGRAM" ), _name.c_str() );
                _valid = false;
                return ShaderResult::Failed;
            }

            gl46core::glProgramParameteri( _handle, gl46core::GL_PROGRAM_BINARY_RETRIEVABLE_HINT, gl46core::GL_FALSE );
            gl46core::glProgramParameteri( _handle, gl46core::GL_PROGRAM_SEPARABLE,               gl46core::GL_TRUE );
        }

        // A submitted program counts the time spent submitting it, not the frames it waited for its first bind
        const D64  binaryStartUS      = Time::App::ElapsedMicroseconds() - ( submitted ? _submitDurationUS : 0.0 );
        const bool restoredFromBinary = !submitted && restoreProgramBinary();
        _uploadCompiled               = !submitted && !restoredFromBinary;
        if (restoredFromBinary)
        {
            DIVIDE_ASSERT(!_linked);
            _linked = true;
        }
        else if ( useProgramBinary && !submitted )
        {
            // Only a program that is about to be compiled from source needs to keep its binary retrievable
            gl46core::glProgramParameteri(_handle, gl46core::GL_PROGRAM_BINARY_RETRIEVABLE_HINT, gl46core::GL_TRUE);
        }

        bool shouldLink = false;
        size_t submittedStage = 0u;

        const bool usingSPIRV = UsesSPIRVInput( s_spirvSupport, config.debug.renderer.useSPIRVForOpenGL, _loadData );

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

            if ( submitted )
            {
                // The program already links these stages. A stage that failed to compile fails that link.
                gl46core::GLuint&   shader   = _shaderIDs[submittedStage++];
                gl46core::GLboolean compiled = 0;
                gl46core::glGetShaderiv( shader, gl46core::GL_COMPILE_STATUS, &compiled );
                if ( compiled == gl46core::GL_FALSE )
                {
                    // The lazy retry reports any stage that still fails.
                    gl46core::glDetachShader( _handle, shader );
                    gl46core::glDeleteShader( shader );
                    shader = GL_NULL_HANDLE;
                }
                else
                {
                    data._compiled = true;
                }
                continue;
            }

            if constexpr( Config::ENABLE_GPU_VALIDATION )
            {
                timers[1].start();
            }

            const gl46core::GLuint shader = CompileStage( data, usingSPIRV );

            if constexpr(Config::ENABLE_GPU_VALIDATION)
            {
                timingData._stageCompileTime[to_base(data._type)] += getTimerAndReset(timers[1]);
                timers[1].start();
            }

            if ( shader != GL_NULL_HANDLE )
            {
                gl46core::GLboolean compiled = gl46core::GL_FALSE;
                gl46core::glGetShaderiv( shader, gl46core::GL_COMPILE_STATUS, &compiled );
                if ( compiled == gl46core::GL_FALSE )
                {
                    reportCompileFailure( shader, data._type );
                    gl46core::glDeleteShader( shader );
                }
                else
                {
                    _shaderIDs.push_back( shader );
                    gl46core::glAttachShader( _handle, shader );
                    shouldLink     = true;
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

        gl46core::GLboolean linkStatus = gl46core::GL_FALSE;
        gl46core::glGetProgramiv(_handle, gl46core::GL_LINK_STATUS, &linkStatus);

        // If linking failed, show an error, else print the result in debug builds.
        if (linkStatus == gl46core::GL_FALSE)
        {
            if ( !submitted )
            {
                gl46core::GLint logSize = 0;
                gl46core::glGetProgramiv( _handle, gl46core::GL_INFO_LOG_LENGTH, &logSize );
                const size_t maxLogBytes = std::strlen( LOCALE_STR( "GLSL_LINK_PROGRAM_LOG" ) ) + g_validationBufferMaxSize;
                WithBoundedInfoLog( logSize,
                                    maxLogBytes,
                                    [handle = _handle]( const gl46core::GLsizei bufSize,
                                                        gl46core::GLsizei* writtenOut,
                                                        char* destinationOut )
                                    {
                                        gl46core::glGetProgramInfoLog( handle, bufSize, writtenOut, destinationOut );
                                    },
                                    [this]( const char* logText )
                                    {
                                        Console::errorfn( LOCALE_STR( "GLSL_LINK_PROGRAM_LOG" ),
                                                          _name.c_str(),
                                                          logText,
                                                          getGUID() );
                                    } );
            }
            // Release attached stages and reset compilation state so another parent retrying uploadToGPU starts clean
            onParentValidation();
            _linked = false;
            for ( ShaderProgram::LoadData& data : _loadData )
            {
                data._compiled = false;
            }
            glShaderProgram::Idle(_context.context());
            // Early submission links every stage. Retry the lazy path on this bind so a stage
            // that failed to compile can still leave the remaining stages linked, as before.
            if ( submitted )
            {
                return uploadToGPU( config );
            }
            _uploadFailed = true;
        }
        else
        {
            if constexpr(Config::ENABLE_GPU_VALIDATION)
            {
                Console::printfn(LOCALE_STR("GLSL_LINK_PROGRAM_LOG_OK"), _name.c_str(), "[OK]", getGUID(), _handle);
                GLUtil::SetObjectLabel( gl46core::GL_PROGRAM, _handle,
                                        std::string_view{ _name.c_str(), _name.size() } );
            }
            _coverage     = LinkedStages( _loadData );
            _stageMask    = _coverage._linked;
            _valid        = true;
            _uploadFailed = false;
            _loadData = {};

            // A partial fallback cannot be restored under the complete stage set's binary key.
            if ( useProgramBinary && _coverage.complete() )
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
    _loadData = data;
    _coverage = {};

    _valid            = false;
    _linked           = false;
    _compileSubmitted = false;
    _uploadFailed     = false;

    if (_handle != GL_NULL_HANDLE)
    {
        DIVIDE_EXPECTED_CALL( GL_API::DeleteShaderPrograms(1, &_handle) );
    }

    _stageMask = gl46core::UseProgramStageMask::GL_NONE_BIT;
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
    }

    if (_stageMask == gl46core::UseProgramStageMask::GL_NONE_BIT)
    {
        Console::errorfn(LOCALE_STR("ERROR_GLSL_NOT_FOUND"), name().c_str());
        return false;
    }

    return true;
}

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
        const bool spirv = UsesSPIRVInput( s_spirvSupport, config.debug.renderer.useSPIRVForOpenGL, data );
        binaryKey = ProgramBinaryKey( ShaderProgram::DriverInputKey( data, spirv ) );
        if (binaryKey != 0u)
        {
            // A missing file is the cold path: the first upload compiles from source and saves the binary
            const bool cachedBinaryRead = ShaderCache::ReadBinary(ShaderCache::BinaryDirectory(), ProgramBinaryFileName(ret._fileHash), programBinary);
            DIVIDE_UNUSED(cachedBinaryRead);
        }
    }

    {
        LockGuard<SharedMutex> w_lock(ShaderModule::s_shaderNameLock);
        auto& shader_ptr = s_shaderNameMap[ret._fileHash];
        if (shader_ptr == nullptr || shader_ptr->generation() < ret._generation )
        {
            shader_ptr.reset( new glShader( context, name, ret._generation ) );

            // At this stage, we have a valid Shader object, so load the source code
            glShader* shader = static_cast<glShader*>( shader_ptr.get() );
            DIVIDE_EXPECTED_CALL( shader->load( data, binaryKey, MOV( programBinary ) ) );
            if ( shader->_programBinary.empty() && g_earlyCompilesEnabled.load( std::memory_order_acquire ) )
            {
                g_earlyCompiles.enqueue( EarlyCompile{ ret._fileHash, ret._generation, shader->getGUID() } );
            }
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
    const PushConstantsState usage = _coverage._pushConstants;
    DIVIDE_GPU_ASSERT( usage != PushConstantsState::NOT_CHECKED );
    if ( usage != PushConstantsState::NOT_USED )
    {
        const auto flags = pushConstants.dataFlags();
        if ( ( flags & to_base( PushConstantsStruct::DataFlags::FIRST ) ) != 0u &&
             ( usage == PushConstantsState::USED_SLOT_1 || usage == PushConstantsState::USED_BOTH ) )
        {
            gl46core::glProgramUniformMatrix4fv(_handle, ShaderProgram::GL_PUSH_CONSTANTS_LOCATION, 1, gl46core::GL_FALSE, pushConstants.data[0].mat);
        }
        if ( ( flags & to_base( PushConstantsStruct::DataFlags::SECOND ) ) != 0u &&
             ( usage == PushConstantsState::USED_SLOT_2 || usage == PushConstantsState::USED_BOTH ) )
        {
            gl46core::glProgramUniformMatrix4fv(_handle, ShaderProgram::GL_PUSH_CONSTANTS_LOCATION + 1, 1, gl46core::GL_FALSE, pushConstants.data[1].mat);
        }
    }
}
} // namespace Divide
