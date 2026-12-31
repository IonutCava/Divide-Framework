// Copyright (c) 2026 DIVIDE-Studio

#include "Headers/ShaderProgram.h"
#include "Headers/GLSLToSPIRV.h"
#include "Headers/SampledImageResolver.h"
#include "Headers/WarmupCounters.h"

#include "Managers/Headers/ProjectManager.h"

#include "Rendering/Headers/Renderer.h"
#include "Geometry/Material/Headers/Material.h"
#include "Scenes/Headers/SceneShaderData.h"
#include "Scenes/Headers/SceneEnvironmentProbePool.h"

#include "Core/Headers/Configuration.h"
#include "Core/Headers/PlatformContext.h"
#include "Core/Headers/TaskPool.h"
#include "Core/Resources/Headers/ResourceCache.h"
#include "Core/Time/Headers/ApplicationTimer.h"

#include "Platform/Video/Headers/GFXDevice.h"
#include "Platform/Video/Headers/DepthConvention.h"
#include "Platform/Video/Textures/Headers/Texture.h"
#include "Platform/Video/Shaders/glsw/Headers/glsw.h"

#include "Platform/File/Headers/FileManagement.h"
#include "Platform/File/Headers/FileUpdateMonitor.h"
#include "Platform/File/Headers/FileWatcherManager.h"

#include <cstdarg>
#include <cstdio>

extern "C"
{
    #include <cppdef.h>
    #include <fpp.h>
}

#include <vulkan/vulkan.hpp>
#include "Utility/Headers/Localization.h"

namespace Divide
{

    namespace TypeUtil
    {
        const char* DescriptorSetUsageToString( const DescriptorSetUsage setUsage ) noexcept
        {
            return Names::descriptorSetUsage[to_base( setUsage )];
        }

        DescriptorSetUsage StringToDescriptorSetUsage( const string& name )
        {
            for ( U8 i = 0; i < to_U8( DescriptorSetUsage::COUNT ); ++i )
            {
                if ( strcmp( name.c_str(), Names::descriptorSetUsage[i] ) == 0 )
                {
                    return static_cast<DescriptorSetUsage>(i);
                }
            }

            return DescriptorSetUsage::COUNT;
        }
    };

    constexpr size_t s_maxHeaderRecursionLevel = 64u;
    
    NO_DESTROY Mutex ShaderProgram::s_atomLock;
    NO_DESTROY SharedMutex ShaderProgram::g_cacheLock;
    NO_DESTROY ShaderProgram::AtomMap ShaderProgram::s_atoms;

    I64 ShaderProgram::s_shaderFileWatcherID = -1;
    NO_DESTROY ResourcePath ShaderProgram::shaderAtomLocationPrefix[to_base( ShaderType::COUNT ) + 1];
    U64 ShaderProgram::shaderAtomExtensionHash[to_base( ShaderType::COUNT ) + 1];
    NO_DESTROY Str<8> ShaderProgram::shaderAtomExtensionName[to_base( ShaderType::COUNT ) + 1];

    NO_DESTROY ShaderProgram::ShaderQueue ShaderProgram::s_recompileQueue;
    NO_DESTROY ShaderProgram::ShaderQueue ShaderProgram::s_recompileFailedQueue;
    Mutex ShaderProgram::s_recompileQueueLock;
    std::atomic_size_t ShaderProgram::s_queuedRecompileCount{ 0u };
    ShaderProgram::ShaderProgramMap ShaderProgram::s_shaderPrograms;
    ShaderProgram::LastRequestedShader ShaderProgram::s_lastRequestedShaderProgram = {};

    SharedMutex ShaderProgram::s_programLock;
    std::atomic_int ShaderProgram::s_shaderCount;

    ShaderProgram::BindingSetData ShaderProgram::s_bindingsPerSet;
    ShaderProgram::BindingSlotCounters ShaderProgram::s_bindingSlots;

    NO_DESTROY static UpdateListener g_sFileWatcherListener(
        []( const std::string_view dir, const std::string_view atomName, const FileUpdateEvent evt )
        {
            ShaderProgram::OnAtomChange( dir, atomName, evt );
        }
    );

    namespace Preprocessor
    {
        struct WorkData
        {
            string _input;
            std::string_view _fileName;

            std::array<char, 16 << 10> _scratch{};
            string _depends = "";
            string _default = "";
            string _output = "";

            U32 _scratchPos = 0u;
            U32 _fGetsPos = 0u;
            bool _firstError = true;
        };

        constexpr U8 g_maxTagCount = 64;

        NO_DESTROY thread_local static WorkData g_workData;
        NO_DESTROY thread_local static fppTag g_tags[g_maxTagCount]{};
        NO_DESTROY thread_local static fppTag* g_tagHead = g_tags;

        namespace Callback
        {
            FORCE_INLINE void AddDependency( const char* file, void* userData )
            {
                static_cast<WorkData*>(userData)->_depends.append(Util::StringFormat("\n{}", file));
            }

            static char* Input( char* buffer, const int size, void* userData ) noexcept
            {
                WorkData* work = static_cast<WorkData*>(userData);
                if ( size <= 1 || work->_fGetsPos >= work->_input.size() )
                {
                    return nullptr;
                }

                int i = 0;
                while ( work->_fGetsPos < work->_input.size() && i < size - 1 )
                {
                    const char ch = work->_input[work->_fGetsPos++];
                    buffer[i++] = ch;
                    if ( ch == '\n' )
                    {
                        break;
                    }
                }
                buffer[i] = '\0';
                return buffer;
            }

            FORCE_INLINE void Output( const int ch, void* userData )
            {
                static_cast<WorkData*>(userData)->_output += static_cast<char>(ch);
            }

            static char* Scratch( const std::string_view fileName )
            {
                char* result = &g_workData._scratch[g_workData._scratchPos];
                strncpy( result, fileName.data(),fileName.size() );
                g_workData._scratchPos += to_U32( fileName.size() ) + 1;

                return result;
            }

            static void Error( void* userData, const char* format, va_list args )
            {
                WorkData* work = static_cast<WorkData*>(userData);

                string message;
                va_list argsCopy;
                va_copy( argsCopy, args );
                const int length = vsnprintf( nullptr, 0, format, argsCopy );
                va_end( argsCopy );
                if ( length >= 0 )
                {
                    message.resize( to_size(length) + 1u );
                    vsnprintf( message.data(), message.size(), format, args );
                    message.resize( to_size(length) );
                }
                else
                {
                    message = "Unable to format GLSL preprocessor diagnostic";
                }
                
                if ( work->_firstError )
                {
                    work->_firstError = false;
                    Console::errorfn( "------------------------------------------" );
                    Console::errorfn( LOCALE_STR( "ERROR_GLSL_PARSE_ERROR_NAME_SHORT" ), work->_fileName );
                }

                if ( !message.empty() )
                {
                    Console::errorfn( LOCALE_STR( "ERROR_GLSL_PARSE_ERROR_MSG" ), message );
                }
                else
                {
                    Console::errorfn( "------------------------------------------\n" );
                }
            }
        }

        static void OnThreadCreated()
        {
            g_tagHead = g_tags;
            const auto setTag = []( const int tag, void* value )
            {
                g_tagHead->tag = tag;
                g_tagHead->data = value;
                ++g_tagHead;
            };

            const auto setFlag = []( const int tag, bool flag )
            {
                static bool data = true;

                g_tagHead->tag = tag;
                g_tagHead->data = (flag ? &data : nullptr);
                ++g_tagHead;
            };

            setFlag( FPPTAG_KEEPCOMMENTS, false );
            setFlag( FPPTAG_IGNORE_NONFATAL, false );
            setFlag( FPPTAG_IGNORE_CPLUSPLUS, false );
            setFlag( FPPTAG_LINE, false );
            setFlag( FPPTAG_WARNILLEGALCPP, false );
            setFlag( FPPTAG_OUTPUTLINE, false );
            setFlag( FPPTAG_IGNOREVERSION, false );
            setFlag( FPPTAG_OUTPUTINCLUDES, false );
            setFlag( FPPTAG_OUTPUTBALANCE, true );
            setFlag( FPPTAG_OUTPUTSPACE, true );
            setFlag( FPPTAG_NESTED_COMMENTS, true );
            setFlag( FPPTAG_WARN_NESTED_COMMENTS, false );
            setFlag( FPPTAG_WARNMISSINCLUDE, false );
            setFlag( FPPTAG_RIGHTCONCAT, true );
            setFlag( FPPTAG_DISPLAYFUNCTIONS, false );
            setFlag( FPPTAG_WEBMODE, false );

            setTag( FPPTAG_DEPENDS, (void*)Callback::AddDependency );
            setTag( FPPTAG_INPUT, (void*)Callback::Input );
            setTag( FPPTAG_OUTPUT, (void*)Callback::Output );
            setTag( FPPTAG_ERROR, (void*)Callback::Error );

            setTag( FPPTAG_USERDATA, &g_workData );

        }

        static bool PreProcessMacros( const std::string_view fileName, string& sourceInOut )
        {
            PROFILE_SCOPE( "Shader macro preprocessing", Profiler::Category::Streaming );

            if ( sourceInOut.empty() )
            {
                return false;
            }

            g_workData = {};
            g_workData._input = sourceInOut;
            g_workData._fileName = fileName;
            std::erase( g_workData._input, '\r' );

            fppTag* tagptr = g_tagHead;

            tagptr->tag = FPPTAG_INPUT_NAME;
            tagptr->data = (void*)Callback::Scratch( fileName );
            ++tagptr;

            tagptr->tag = FPPTAG_END;
            tagptr->data = nullptr;
            ++tagptr;

            bool ret = false;
            if ( fppPreProcess( g_tags ) == 0 )
            {
                ret = true;
                sourceInOut = g_workData._output;
            }

            return ret;
        }

    } //Preprocessor

    namespace
    {
        bool s_useShaderCache = true;
        bool s_loadCachedSpirV = true; ///< OpenGL consumes cached GLSL and needs SPIR-V only for its SPIR-V ingestion path
        RenderAPI s_renderAPI = RenderAPI::COUNT;
        std::atomic<U64> s_generatedHeaderHash{ 0u }; ///< Fingerprint of InitGLSW's generated header; keys the shader cache

        std::atomic<U32> s_sourceGeneration{ 0u }; ///< Bumped whenever a shader source or atom changes on disk
        SharedMutex s_sourceHashLock;
        NO_DESTROY hashMap<U64 /*file name hash*/, U64 /*content hash*/> s_sourceHashes;
        NO_DESTROY ShaderCache::Stats s_cacheStats;

        constexpr std::array s_uniformSlots{ PerDrawSlot::UBO_0, PerDrawSlot::UBO_1 };
        /// Bump when preprocessing or compilation changes meaning, so every run after the change starts a new cache folder
        constexpr U32 s_shaderCacheVersion = 2u;
    }

    ResourcePath ShaderCache::BackendDirectory( const RenderAPI api )
    {
        switch ( api )
        {
            case RenderAPI::OpenGL:       return Paths::Shaders::g_cacheLocationGL;
            case RenderAPI::Vulkan:       return Paths::Shaders::g_cacheLocationVK;
            case RenderAPI::NRI_Vulkan:   return ResourcePath{ "NRI_Vulkan" };
            case RenderAPI::NRI_D3D12:    return ResourcePath{ "NRI_D3D12" };
            case RenderAPI::NRI_D3D11:    return ResourcePath{ "NRI_D3D11" };
            case RenderAPI::NRI_None:     return ResourcePath{ "NRI_None" };
            case RenderAPI::None:
            default:                      return ResourcePath{ "None" };
        }
    }

    namespace
    {
        [[nodiscard]] ResourcePath ShaderBuildCacheLocation()
        {
            return Paths::Shaders::g_cacheLocation / Paths::g_buildTypeLocation;
        }

        [[nodiscard]] ResourcePath ShaderBackendCacheLocation()
        {
            return ShaderBuildCacheLocation() / ShaderCache::BackendDirectory( s_renderAPI );
        }

        [[nodiscard]] string VariantName()
        {
            size_t variantHash = s_generatedHeaderHash.load();
            Util::Hash_combine( variantHash, s_shaderCacheVersion );
            return Util::StringFormat( "{:016x}", variantHash );
        }

        [[nodiscard]] ResourcePath ShaderVariantCacheLocation()
        {
            return ShaderBackendCacheLocation() / ResourcePath{ VariantName() };
        }

        [[nodiscard]] ResourcePath SpvCacheLocation()
        {
            return ShaderVariantCacheLocation() / Paths::Shaders::g_cacheLocationSpv;
        }

        [[nodiscard]] ResourcePath ReflCacheLocation()
        {
            return ShaderVariantCacheLocation() / Paths::Shaders::g_cacheLocationRefl;
        }

        [[nodiscard]] ResourcePath TxtCacheLocation()
        {
            return ShaderVariantCacheLocation() / Paths::Shaders::g_cacheLocationText;
        }

        [[nodiscard]] U64 ElapsedUS( const D64 startUS ) noexcept
        {
            return to_U64( std::max( Time::App::ElapsedMicroseconds() - startUS, 0. ) );
        }

        [[nodiscard]] ResourcePath TxtTargetName( const Str<256>& fileName )
        {
            return ResourcePath{ fileName.c_str() };
        }

        [[nodiscard]] ResourcePath SpvTargetName( const Str<256>& fileName )
        {
            return ResourcePath{ fileName + "." + Paths::Shaders::g_SPIRVExt.c_str() };
        }

        [[nodiscard]] ResourcePath ReflTargetName( const Str<256>& fileName )
        {
            return ResourcePath{ fileName + "." + Paths::Shaders::g_ReflectionExt.c_str() };
        }

        [[nodiscard]] bool DeleteCacheLocked( const ShaderProgram::LoadData::ShaderCacheType type, const Str<256>& fileName )
        {
            FileError err = FileError::NONE;
            switch ( type )
            {
                case ShaderProgram::LoadData::ShaderCacheType::REFLECTION: err = deleteFile( ReflCacheLocation(), ReflTargetName( fileName ).string() ); break;
                case ShaderProgram::LoadData::ShaderCacheType::GLSL: err = deleteFile( TxtCacheLocation(), TxtTargetName( fileName ).string() ); break;
                case ShaderProgram::LoadData::ShaderCacheType::SPIRV: err = deleteFile( SpvCacheLocation(), SpvTargetName( fileName ).string() ); break;

                default:
                case ShaderProgram::LoadData::ShaderCacheType::COUNT: err = FileError::FILE_EMPTY; return false;
            }

            return err == FileError::NONE || err == FileError::FILE_NOT_FOUND;
        }

        [[nodiscard]] bool DeleteCache( const ShaderProgram::LoadData::ShaderCacheType type, const Str<256>& fileName )
        {
            LockGuard<SharedMutex> w_lock( ShaderProgram::g_cacheLock );
            if ( type == ShaderProgram::LoadData::ShaderCacheType::COUNT )
            {
                bool ret = false;
                ret = DeleteCacheLocked( ShaderProgram::LoadData::ShaderCacheType::REFLECTION, fileName ) || ret;
                ret = DeleteCacheLocked( ShaderProgram::LoadData::ShaderCacheType::GLSL, fileName ) || ret;
                ret = DeleteCacheLocked( ShaderProgram::LoadData::ShaderCacheType::SPIRV, fileName ) || ret;
                return ret;

            }

            return DeleteCacheLocked( type, fileName );
        }
    };

    ResourcePath ShaderCache::BinaryDirectory()
    {
        return ShaderVariantCacheLocation() / Paths::Shaders::g_cacheLocationBin;
    }

    ShaderCache::Stats& ShaderCache::GetStats() noexcept
    {
        return s_cacheStats;
    }

    U64 ShaderCache::HashBytes( const std::span<const Byte> bytes ) noexcept
    {
        U64 hash = val_64_const;

        // Eight bytes per step keeps multi-megabyte pipeline caches cheap to verify
        const size_t wordCount = bytes.size() / sizeof( U64 );
        for ( size_t i = 0u; i < wordCount; ++i )
        {
            U64 word = 0u;
            std::memcpy( &word, bytes.data() + i * sizeof( U64 ), sizeof( U64 ) );
            hash = ( hash ^ word ) * prime_64_const;
        }

        for ( const Byte byte : bytes.subspan( wordCount * sizeof( U64 ) ) )
        {
            hash = ( hash ^ std::to_integer<U64>( byte ) ) * prime_64_const;
        }

        return CombineFingerprint( hash, bytes.size() );
    }

    ShaderCache::BinaryHeader ShaderCache::MakeBinaryHeader( const U64 driverHash, const U64 contentKey, const U32 format, const std::span<const Byte> payload ) noexcept
    {
        BinaryHeader header{};
        header._driverHash = driverHash;
        header._contentKey = contentKey;
        header._payloadHash = HashBytes( payload );
        header._format = format;
        header._payloadSize = to_U32( payload.size() );
        return header;
    }

    std::span<const Byte> ShaderCache::ValidateBinary( const std::span<const Byte> file, const U64 driverHash, const U64 contentKey, U32& formatOut ) noexcept
    {
        if ( file.size() <= sizeof( BinaryHeader ) )
        {
            return {};
        }

        BinaryHeader header{};
        std::memcpy( &header, file.data(), sizeof( BinaryHeader ) );

        const std::span<const Byte> payload = file.subspan( sizeof( BinaryHeader ) );
        if ( header._magic != BinaryHeader::MAGIC ||
             header._version != BinaryHeader::VERSION ||
             header._driverHash != driverHash ||
             header._contentKey != contentKey ||
             header._payloadSize != payload.size() ||
             header._payloadHash != HashBytes( payload ) )
        {
            return {};
        }

        formatOut = header._format;
        return file.subspan( sizeof( BinaryHeader ) );
    }

    bool ShaderCache::ReadBinary( const ResourcePath& directory, const std::string_view fileName, vector<Byte>& fileOut )
    {
        fileOut.clear();

        std::ifstream stream;
        if ( readFile( directory, fileName, FileType::BINARY, stream ) != FileError::NONE )
        {
            return false;
        }

        stream.seekg( 0, std::ios::end );
        const std::streamoff fileSize = stream.tellg();
        if ( fileSize <= 0 )
        {
            return false;
        }

        stream.seekg( 0 );
        fileOut.resize( to_size( fileSize ) );
        stream.read( reinterpret_cast<char*>( fileOut.data() ), fileSize );
        if ( !stream )
        {
            fileOut.clear();
            return false;
        }

        return true;
    }

    bool ShaderCache::WriteBinary( const ResourcePath& directory, const std::string_view fileName, const BinaryHeader& header, const std::span<const Byte> payload )
    {
        if ( payload.empty() )
        {
            return false;
        }

        const std::array<std::span<const Byte>, 2u> parts{ { std::as_bytes( std::span{ &header, 1u } ), payload } };
        if ( writeFileReplacing( directory, fileName, parts ) != FileError::NONE )
        {
            return false;
        }

        s_cacheStats._binarySaves.fetch_add( 1u, std::memory_order_relaxed );
        return true;
    }

    void ShaderCache::WriteBinaryAsync( PlatformContext& context, const ResourcePath& directory, const std::string_view fileName, const U64 driverHash, const U64 contentKey, const U32 format, vector<Byte>&& payload )
    {
        struct PendingWrite
        {
            ResourcePath _directory;
            string _fileName;
            vector<Byte> _payload;
            U64 _driverHash{ 0u };
            U64 _contentKey{ 0u };
            U32 _format{ 0u };
        };

        auto pending = std::make_shared<PendingWrite>();
        pending->_directory = directory;
        pending->_fileName = fileName;
        pending->_payload = MOV( payload );
        pending->_driverHash = driverHash;
        pending->_contentKey = contentKey;
        pending->_format = format;

        Task* task = CreateTask( nullptr, [pending]( const Task& )
        {
            const BinaryHeader header = MakeBinaryHeader( pending->_driverHash, pending->_contentKey, pending->_format, pending->_payload );
            if ( !WriteBinary( pending->_directory, pending->_fileName, header, pending->_payload ) )
            {
                Console::warnfn( LOCALE_STR( "WARN_SHADER_SHADERCACHE_UNABLE_SAVE_DRIVER_BINARY" ), pending->_fileName.c_str() );
            }
        } );
        context.taskPool( TaskPoolType::LOW_PRIORITY ).enqueue( *task, TaskPriority::HIGH );
    }

    vector<string> ShaderCache::SelectStaleVariants( const std::span<const Variant> variants, const std::string_view current, const size_t keepCount, const I64 protectedSince )
    {
        vector<const Variant*> others;
        others.reserve( variants.size() );
        for ( const Variant& variant : variants )
        {
            if ( variant._name != current )
            {
                others.push_back( &variant );
            }
        }

        eastl::sort( others.begin(), others.end(), []( const Variant* lhs, const Variant* rhs )
        {
            return lhs->_lastUsed != rhs->_lastUsed ? lhs->_lastUsed > rhs->_lastUsed : lhs->_name < rhs->_name;
        } );

        vector<string> stale;
        for ( size_t i = keepCount > 0u ? keepCount - 1u : 0u; i < others.size(); ++i )
        {
            if ( others[i]->_lastUsed < protectedSince )
            {
                stale.push_back( others[i]->_name );
            }
        }
        return stale;
    }

    U32 ShaderCache::PruneVariants( const ResourcePath& parent, const std::string_view current, const size_t keepCount, const std::chrono::hours gracePeriod )
    {
        const I64 now = fileSystemTimeNow();
        const I64 protectedSince = now - to_I64( std::chrono::duration_cast<std::chrono::seconds>( gracePeriod ).count() );

        // A folder's own write time only follows its direct children, so a cache hit deeper down would not count as a use.
        // The folder in use does not exist yet on a cold run.
        const FileError stampError = setPathLastWriteTime( parent / current, now );
        DIVIDE_UNUSED( stampError );

        vector<ResourcePath> directories;
        if ( !getAllDirectoriesInDirectory( parent, directories ) )
        {
            return 0u;
        }

        vector<Variant> variants;
        for ( const ResourcePath& directory : directories )
        {
            const string name = directory.string();
            I64 lastUsed = 0;
            if ( pathLastWriteTime( parent / directory, lastUsed ) != FileError::NONE )
            {
                lastUsed = 0;
            }
            variants.push_back( Variant{ ._name = name, ._lastUsed = lastUsed } );
        }

        U32 removed = 0u;
        for ( const string& stale : SelectStaleVariants( variants, current, keepCount, protectedSince ) )
        {
            if ( removeDirectory( parent / stale ) == FileError::NONE )
            {
                ++removed;
            }
        }

        s_cacheStats._variantsPruned.fetch_add( removed, std::memory_order_relaxed );
        return removed;
    }

    void ShaderCache::PruneStaleVariantsAsync( PlatformContext& context )
    {
        if ( !s_useShaderCache )
        {
            return;
        }

        // Every folder in the backend directory is a cache variant; the pipeline cache next to them is a file
        Task* task = CreateTask( nullptr, [parent = ShaderBackendCacheLocation(), current = VariantName()]( const Task& )
        {
            const U32 removed = PruneVariants( parent, current, Config::Shaders::MAX_CACHE_VARIANTS,
                                               std::chrono::hours{ Config::Shaders::CACHE_VARIANT_GRACE_HOURS } );
            if ( removed > 0u )
            {
                Console::printfn( LOCALE_STR( "LOG_SHADER_SHADERCACHE_REMOVED_UNUSED_FOLDER_S_FROM" ), removed, parent.string() );
            }
        } );
        context.taskPool( TaskPoolType::LOW_PRIORITY ).enqueue( *task );
    }

    void ShaderCache::LogStats()
    {
        const auto toMS = []( const std::atomic<U64>& microseconds )
        {
            return Time::MicrosecondsToMilliseconds<D64>( microseconds.load( std::memory_order_relaxed ) );
        };

        const Stats& stats = s_cacheStats;
        Console::printfn( "[ShaderCache] backend={} enabled={} stages: hit={} miss={} stale={} hitMS={:.1f} missMS={:.1f} "
                          "binaries: hit={} miss={} rejected={} saved={} hitMS={:.1f} missMS={:.1f} prunedVariants={}",
                          s_renderAPI != RenderAPI::COUNT ? Names::renderAPI[to_base( s_renderAPI )] : "None",
                          s_useShaderCache,
                          stats._stageHits.load( std::memory_order_relaxed ),
                          stats._stageMisses.load( std::memory_order_relaxed ),
                          stats._stageStale.load( std::memory_order_relaxed ),
                          toMS( stats._stageHitUS ),
                          toMS( stats._stageMissUS ),
                          stats._binaryHits.load( std::memory_order_relaxed ),
                          stats._binaryMisses.load( std::memory_order_relaxed ),
                          stats._binaryRejected.load( std::memory_order_relaxed ),
                          stats._binarySaves.load( std::memory_order_relaxed ),
                          toMS( stats._binaryHitUS ),
                          toMS( stats._binaryMissUS ),
                          stats._variantsPruned.load( std::memory_order_relaxed ) );

        std::array<char, 768> warmupLine{};
        const std::string_view warmup = Warmup::FormatReport( Warmup::GetCounters().report(), warmupLine );
        Console::printfn( "[ShaderCache] {}", warmup );
    }

    bool ShaderProgram::RefreshSourceHash( const ResourcePath& directory, const std::string_view fileName )
    {
        string source;
        const bool readable = readFile( directory, fileName, FileType::TEXT, source ) == FileError::NONE;

        LockGuard<SharedMutex> w_lock( s_sourceHashLock );
        if ( readable )
        {
            s_sourceHashes[_ID( fileName )] = ShaderCache::HashSourceText( source );
        }
        else
        {
            s_sourceHashes.erase( _ID( fileName ) );
        }
        return readable;
    }

    void ShaderProgram::SetSourceHash( const U64 nameHash, const U64 contentHash )
    {
        LockGuard<SharedMutex> w_lock( s_sourceHashLock );
        s_sourceHashes[nameHash] = contentHash;
    }

    void ShaderProgram::ClearSourceHashes()
    {
        LockGuard<SharedMutex> w_lock( s_sourceHashLock );
        s_sourceHashes.clear();
    }

    bool ShaderProgram::SourceFingerprint( const std::string_view sourceFile, const eastl::vector_set<U64>& atomIDs, U64& fingerprintOut )
    {
        fingerprintOut = 0u;

        SharedLock<SharedMutex> r_lock( s_sourceHashLock );
        const auto source = s_sourceHashes.find( _ID( sourceFile ) );
        if ( source == s_sourceHashes.cend() )
        {
            return false;
        }

        U64 fingerprint = source->second;
        for ( const U64 atomID : atomIDs )
        {
            const auto atom = s_sourceHashes.find( atomID );
            if ( atom == s_sourceHashes.cend() )
            {
                return false;
            }
            fingerprint = ShaderCache::CombineFingerprint( fingerprint, atom->second );
        }

        fingerprintOut = fingerprint != 0u ? fingerprint : 1u;
        return true;
    }

    U64 ShaderProgram::DriverInputKey( const ShaderLoadData& stages, const bool spirvInput ) noexcept
    {
        U64 key = ShaderCache::CombineFingerprint( val_64_const, spirvInput ? 1u : 0u );
        for ( const LoadData& stage : stages )
        {
            if ( stage._type == ShaderType::COUNT )
            {
                continue;
            }
            if ( stage._sourceFingerprint == 0u )
            {
                return 0u;
            }

            // Hash what the driver compiles, not what it was generated from: the same sources produce different
            // text when an earlier stage moves this stage's loose uniform block
            const std::span<const Byte> driverInput = spirvInput && !stage._sourceCodeSpirV.empty()
                                                          ? std::as_bytes( std::span{ stage._sourceCodeSpirV } )
                                                          : std::as_bytes( std::span{ stage._sourceCodeGLSL.data(), stage._sourceCodeGLSL.size() } );
            key = ShaderCache::CombineFingerprint( key, to_base( stage._type ) );
            key = ShaderCache::CombineFingerprint( key, ShaderCache::HashBytes( driverInput ) );
        }

        return std::max<U64>( key, 1u );
    }

    void ShaderProgram::HashShaderSources()
    {
        FileList list{};
        const auto hashDirectory = [&list]( const ResourcePath& directory, const char* extensionNoDot )
        {
            list.resize( 0 );
            if ( getAllFilesInDirectory( directory, list, extensionNoDot ) )
            {
                for ( const FileEntry& it : list )
                {
                    if ( !RefreshSourceHash( directory, it._name.string() ) )
                    {
                        Console::errorfn( LOCALE_STR( "ERROR_SHADER_CACHE_UNABLE_HASH_SHADER_SOURCE" ), it._name.string() );
                    }
                }
            }
        };

        hashDirectory( Paths::Shaders::GLSL::g_GLSLShaderLoc, "glsl" );
        for ( U8 i = 0u; i < to_base( ShaderType::COUNT ) + 1; ++i )
        {
            hashDirectory( shaderAtomLocationPrefix[i], nullptr );
        }
    }

    bool ShaderProgram::InitGLSW( const RenderAPI renderingAPI, const Configuration& config )
    {
        // Fingerprint every generated header line so that config-derived values (cluster budget, probe resolution,
        // binding maps, etc.) become part of the shader cache identity.
        U64 generatedHeaderHash = val_64_const;
        const auto AppendToShaderHeader = [&generatedHeaderHash]( const ShaderType type, const string& entry )
        {
            const char* stageName = type != ShaderType::COUNT ? Names::shaderTypes[to_U8( type )] : "";
            generatedHeaderHash = _ID( entry.c_str(), _ID( stageName, generatedHeaderHash ) );
            glswAddDirectiveToken( stageName, entry.c_str() );
        };

        // Shaders name slots as DESCRIPTOR_SET_RESOURCE(PER_FRAME, SHADOW_SINGLE). Every slot gets a SET_NAME define holding
        // its binding: the OpenGL binding point (unique per resource type across all sets) or the index inside the set (Vulkan).
        // The resource macros paste SET and BINDING directly, so neither argument is macro-expanded first.
        const auto AppendResourceBindingSlots = [&AppendToShaderHeader]( const bool targetOpenGL )
        {
            const auto AppendSlotDefines = [&]( const DescriptorSetUsage setUsage, const std::span<const char* const> slotNames )
            {
                const char* setName = TypeUtil::DescriptorSetUsageToString( setUsage );
                for ( U8 i = 0u; i < slotNames.size(); ++i )
                {
                    const U8 binding = targetOpenGL ? ShaderProgram::GetGLBindingForDescriptorSlot( setUsage, i ) : i;
                    AppendToShaderHeader( ShaderType::COUNT, Util::StringFormat( "#define {}_{} {}", setName, slotNames[i], binding ).c_str() );
                }
                AppendToShaderHeader( ShaderType::COUNT, Util::StringFormat( "#define {}_SET {}", setName, to_base( setUsage ) ).c_str() );
            };
            AppendSlotDefines( DescriptorSetUsage::PER_DRAW,  Names::perDrawSlot );
            AppendSlotDefines( DescriptorSetUsage::PER_BATCH, Names::perBatchSlot );
            AppendSlotDefines( DescriptorSetUsage::PER_PASS,  Names::perPassSlot );
            AppendSlotDefines( DescriptorSetUsage::PER_FRAME, Names::perFrameSlot );

            if ( targetOpenGL )
            {
                AppendToShaderHeader( ShaderType::COUNT, "#define DESCRIPTOR_SET_RESOURCE(SET, BINDING) layout(binding = SET ## _ ## BINDING)" );
                AppendToShaderHeader( ShaderType::COUNT, "#define DESCRIPTOR_SET_RESOURCE_OFFSET(SET, BINDING, OFFSET) layout(binding = SET ## _ ## BINDING, offset = OFFSET)" );
                AppendToShaderHeader( ShaderType::COUNT, "#define DESCRIPTOR_SET_RESOURCE_LAYOUT(SET, BINDING, LAYOUT) layout(binding = SET ## _ ## BINDING, LAYOUT)" );
                AppendToShaderHeader( ShaderType::COUNT, "#define DESCRIPTOR_SET_RESOURCE_OFFSET_LAYOUT(SET, BINDING, OFFSET, LAYOUT) layout(binding = SET ## _ ## BINDING, offset = OFFSET, LAYOUT)" );
            }
            else
            {
                AppendToShaderHeader( ShaderType::COUNT, "#define DESCRIPTOR_SET_RESOURCE(SET, BINDING) layout(set = SET ## _SET, binding = SET ## _ ## BINDING)" );
                AppendToShaderHeader( ShaderType::COUNT, "#define DESCRIPTOR_SET_RESOURCE_OFFSET(SET, BINDING, OFFSET) layout(set = SET ## _SET, binding = SET ## _ ## BINDING, offset = OFFSET)" );
                AppendToShaderHeader( ShaderType::COUNT, "#define DESCRIPTOR_SET_RESOURCE_LAYOUT(SET, BINDING, LAYOUT) layout(set = SET ## _SET, binding = SET ## _ ## BINDING, LAYOUT)" );
                AppendToShaderHeader( ShaderType::COUNT, "#define DESCRIPTOR_SET_RESOURCE_OFFSET_LAYOUT(SET, BINDING, OFFSET, LAYOUT) layout(set = SET ## _SET, binding = SET ## _ ## BINDING, offset = OFFSET, LAYOUT)" );
            }
        };

        constexpr std::pair<const char*, const char*> shaderVaryings[] =
        {
            { "vec4"       , "_vertexW"},        
            { "vec4"       , "_vertexWV"},       
            { "vec3"       , "_normalWV"},       
            { "vec2"       , "_texCoord"},       
            { "flat uvec4" , "_indirectionIDs"}, 
            { "flat uint"  , "_LoDLevel"},       
            { "flat uint"  , "_viewAttached"},
        };

        constexpr const char* crossTypeGLSLHLSL = "#define float2 vec2\n"
            "#define float3 vec3\n"
            "#define float4 vec4\n"
            "#define int2 ivec2\n"
            "#define int3 ivec3\n"
            "#define int4 ivec4\n"
            "#define float2x2 mat2\n"
            "#define float3x3 mat3\n"
            "#define float4x4 mat4\n"
            "#define lerp mix";

        const auto getPassData = [&]( const ShaderType type ) -> string
        {
            string baseString = "     _out.{} = _in[index].{};";
            if ( type == ShaderType::TESSELLATION_CTRL )
            {
                baseString = "    _out[gl_InvocationID].{} = _in[index].{};";
            }

            string passData( "void PassData(in int index) {" );
            passData.append( "\n" );
            for ( const auto& [varType, name] : shaderVaryings )
            {
                passData.append( Util::StringFormat( baseString, name, name ) );
                passData.append( "\n" );
            }

            passData.append( "#if defined(HAS_VELOCITY)\n" );
            passData.append( Util::StringFormat( baseString, "_prevVertexWVP", "_prevVertexWVP" ) );
            passData.append( "\n#endif //HAS_VELOCITY\n" );

            passData.append( "#if defined(ENABLE_TBN)\n" );
            passData.append( Util::StringFormat( baseString, "_tbnWV", "_tbnWV" ) );
            passData.append( "\n#endif //ENABLE_TBN\n" );

            passData.append( "#if defined(USE_VERTEX_COLOUR)\n" );
            passData.append( Util::StringFormat( baseString, "_vertexColour", "_vertexColour" ) );
            passData.append( "\n#endif //USE_VERTEX_COLOUR\n" );

            passData.append( "#if defined(USE_SECOND_UV)\n" );
            passData.append( Util::StringFormat( baseString, "_texCoord1", "_texCoord1" ) );
            passData.append( "\n#endif //USE_SECOND_UV\n" );

            passData.append( "#if defined(ENABLE_VERTEX_OCCLUSION)\n" );
            passData.append( Util::StringFormat( baseString, "_vertexOcclusion", "_vertexOcclusion" ) );
            passData.append( Util::StringFormat( baseString, "_vertexSkyShare", "_vertexSkyShare" ) );
            passData.append( "\n#endif //ENABLE_VERTEX_OCCLUSION\n" );

            passData.append( "#if defined(ENABLE_VERTEX_TRANSMISSION)\n" );
            passData.append( Util::StringFormat( baseString, "_vertexTransmission", "_vertexTransmission" ) );
            passData.append( "\n#endif //ENABLE_VERTEX_TRANSMISSION\n" );

            passData.append( "#if defined(ENABLE_VERTEX_TINT)\n" );
            passData.append( Util::StringFormat( baseString, "_vertexTint", "_vertexTint" ) );
            passData.append( "\n#endif //ENABLE_VERTEX_TINT\n" );

            passData.append( "#if defined(ENABLE_ANCHORED_POSITION)\n" );
            passData.append( Util::StringFormat( baseString, "_anchoredPosition", "_anchoredPosition" ) );
            passData.append( "\n#endif //ENABLE_ANCHORED_POSITION\n" );

            passData.append( "}\n" );

            return passData;
        };

        const auto addVaryings = [&]( const ShaderType type )
        {
            for ( const auto& [varType, name] : shaderVaryings )
            {
                AppendToShaderHeader( type, Util::StringFormat( "    {} {};", varType, name ) );
            }
            AppendToShaderHeader( type, "#if defined(HAS_VELOCITY)" );
            AppendToShaderHeader( type, "    vec4 _prevVertexWVP;" );
            AppendToShaderHeader( type, "#endif //HAS_VELOCITY" );
            
            AppendToShaderHeader( type, "#if defined(ENABLE_TBN)" );
            AppendToShaderHeader( type, "    mat3 _tbnWV;" );
            AppendToShaderHeader( type, "#endif //ENABLE_TBN" );

            AppendToShaderHeader( type, "#if defined(USE_VERTEX_COLOUR)" );
            AppendToShaderHeader( type, "    vec4 _vertexColour;" );
            AppendToShaderHeader( type, "#endif //USE_VERTEX_COLOUR" );

            AppendToShaderHeader( type, "#if defined(USE_SECOND_UV)" );
            AppendToShaderHeader( type, "    vec2 _texCoord1;" );
            AppendToShaderHeader( type, "#endif //USE_SECOND_UV" );

            AppendToShaderHeader( type, "#if defined(ENABLE_VERTEX_OCCLUSION)" );
            AppendToShaderHeader( type, "    float _vertexOcclusion;" );
            AppendToShaderHeader( type, "    float _vertexSkyShare;" );
            AppendToShaderHeader( type, "#endif //ENABLE_VERTEX_OCCLUSION" );

            AppendToShaderHeader( type, "#if defined(ENABLE_VERTEX_TRANSMISSION)" );
            AppendToShaderHeader( type, "    float _vertexTransmission;" );
            AppendToShaderHeader( type, "#endif //ENABLE_VERTEX_TRANSMISSION" );

            AppendToShaderHeader( type, "#if defined(ENABLE_VERTEX_TINT)" );
            AppendToShaderHeader( type, "    vec3 _vertexTint;" );
            AppendToShaderHeader( type, "#endif //ENABLE_VERTEX_TINT" );

            AppendToShaderHeader( type, "#if defined(ENABLE_ANCHORED_POSITION)" );
            AppendToShaderHeader( type, "    vec4 _anchoredPosition;" );
            AppendToShaderHeader( type, "#endif //ENABLE_ANCHORED_POSITION" );
        };

        // Initialize GLSW
        I32 glswState = glswGetCurrentContext() ? 1 : -1;

        if (glswState == -1) 
        {
            glswState = glswInit();
            DIVIDE_GPU_ASSERT( glswState == 1 );
        }

        const U16 reflectionProbeRes = to_U16( nextPOW2( CLAMPED( to_U32( config.rendering.reflectionProbeResolution ), 16u, 4096u ) - 1u ) );

        static_assert(Config::MAX_BONE_COUNT_PER_NODE <= 1024, "ShaderProgram error: too many bones per vert. Can't fit inside UBO");

        // Add our engine specific defines and various code pieces to every GLSL shader
        // Add version as the first shader statement, followed by copyright notice
        AppendToShaderHeader( ShaderType::COUNT, "#version 460" );
        AppendToShaderHeader( ShaderType::COUNT, "___PROGRAM_NAME___" );
        AppendToShaderHeader( ShaderType::COUNT, "/*Copyright (c) 2026 DIVIDE-Studio*/" );
        AppendToShaderHeader( ShaderType::COUNT, "/*Copyright (c) 2009-2026 Ionut Cava*/" );

        if ( renderingAPI == RenderAPI::OpenGL )
        {
            AppendToShaderHeader( ShaderType::COUNT, "#define TARGET_OPENGL" );
            AppendToShaderHeader( ShaderType::COUNT, "#define dvd_VertexIndex gl_VertexID" );
            AppendToShaderHeader( ShaderType::COUNT, "#define dvd_InstanceIndex gl_InstanceID" );
            AppendToShaderHeader( ShaderType::COUNT, "#define DVD_GL_BASE_INSTANCE gl_BaseInstance" );
            AppendToShaderHeader( ShaderType::COUNT, "#define DVD_GL_BASE_VERTEX gl_BaseVertex" );
            AppendToShaderHeader( ShaderType::COUNT, "#define DVD_GL_DRAW_ID gl_DrawID" );
        }
        else
        {
            AppendToShaderHeader( ShaderType::COUNT, "#extension GL_ARB_shader_draw_parameters : require" );
            AppendToShaderHeader( ShaderType::COUNT, "#define TARGET_VULKAN" );
            AppendToShaderHeader( ShaderType::COUNT, "#define dvd_VertexIndex gl_VertexIndex" );
            AppendToShaderHeader( ShaderType::COUNT, "#define dvd_InstanceIndex gl_InstanceIndex" );
            AppendToShaderHeader( ShaderType::COUNT, "#define DVD_GL_BASE_INSTANCE gl_BaseInstanceARB" );
            AppendToShaderHeader( ShaderType::COUNT, "#define DVD_GL_BASE_VERTEX gl_BaseVertexARB" );
            AppendToShaderHeader( ShaderType::COUNT, "#define DVD_GL_DRAW_ID gl_DrawIDARB" );
        }

        AppendToShaderHeader( ShaderType::MESH, "#extension GL_EXT_mesh_shader : require");
        AppendToShaderHeader( ShaderType::TASK, "#extension GL_EXT_mesh_shader : require");

        AppendToShaderHeader( ShaderType::COUNT, crossTypeGLSLHLSL );

        // Add current build environment information to the shaders
        if constexpr ( Config::Build::IS_DEBUG_BUILD )
        {
            AppendToShaderHeader( ShaderType::COUNT, "#define _DEBUG" );
        }
        else if constexpr ( Config::Build::IS_PROFILE_BUILD )
        {
            AppendToShaderHeader( ShaderType::COUNT, "#define _PROFILE" );
        }
        else
        {
            AppendToShaderHeader( ShaderType::COUNT, "#define _RELEASE" );
        }
        AppendToShaderHeader( ShaderType::COUNT, "#define CONCATENATE_IMPL(s1, s2) s1 ## _ ## s2" );
        AppendToShaderHeader( ShaderType::COUNT, "#define CONCATENATE(s1, s2) CONCATENATE_IMPL(s1, s2)" );

        // Shader stage level reflection system. A shader stage must know what stage it's used for
        AppendToShaderHeader( ShaderType::VERTEX, "#define VERT_SHADER" );
        AppendToShaderHeader( ShaderType::FRAGMENT, "#define FRAG_SHADER" );
        AppendToShaderHeader( ShaderType::GEOMETRY, "#define GEOM_SHADER" );
        AppendToShaderHeader( ShaderType::COMPUTE, "#define COMPUTE_SHADER" );
        AppendToShaderHeader( ShaderType::TESSELLATION_EVAL, "#define TESS_EVAL_SHADER" );
        AppendToShaderHeader( ShaderType::TESSELLATION_CTRL, "#define TESS_CTRL_SHADER" );

        // This line gets replaced in every shader at load with the custom list of defines specified by the material
        AppendToShaderHeader( ShaderType::COUNT, "___CUSTOM_DEFINES___" );
        AppendToShaderHeader(ShaderType::COUNT, "___ENGINE_DEFINE_LIST___");

        constexpr float Z_TEST_SIGMA = 0.00001f;
        // ToDo: Automate adding of buffer bindings by using, for example, a TypeUtil::bufferBindingToString -Ionut
        AppendToShaderHeader( ShaderType::COUNT, "#define ALPHA_DISCARD_THRESHOLD " + Util::to_string( Config::ALPHA_DISCARD_THRESHOLD ) + "f" );
        for ( const std::string_view define : DepthConventionShaderDefines() )
        {
            AppendToShaderHeader( ShaderType::COUNT, string{ define } );
        }
        AppendToShaderHeader( ShaderType::COUNT, "#define Z_TEST_SIGMA " + Util::to_string( Z_TEST_SIGMA ) + "f" );
        AppendToShaderHeader( ShaderType::COUNT, "#define INV_Z_TEST_SIGMA " + Util::to_string( 1.f - Z_TEST_SIGMA ) + "f" );
        AppendToShaderHeader( ShaderType::COUNT, "#define MAX_CSM_SPLITS_PER_LIGHT " + Util::to_string( Config::Lighting::MAX_CSM_SPLITS_PER_LIGHT ) );
        AppendToShaderHeader( ShaderType::COUNT, "#define MAX_SHADOW_CASTING_LIGHTS " + Util::to_string( Config::Lighting::MAX_SHADOW_CASTING_LIGHTS ) );
        AppendToShaderHeader( ShaderType::COUNT, "#define MAX_SHADOW_CASTING_DIR_LIGHTS " + Util::to_string( Config::Lighting::MAX_SHADOW_CASTING_DIRECTIONAL_LIGHTS ) );
        AppendToShaderHeader( ShaderType::COUNT, "#define MAX_SHADOW_CASTING_POINT_LIGHTS " + Util::to_string( Config::Lighting::MAX_SHADOW_CASTING_POINT_LIGHTS ) );
        AppendToShaderHeader( ShaderType::COUNT, "#define MAX_SHADOW_CASTING_SPOT_LIGHTS " + Util::to_string( Config::Lighting::MAX_SHADOW_CASTING_SPOT_LIGHTS ) );
        AppendToShaderHeader( ShaderType::COUNT, "#define PLANAR_FILTER_LEVEL_COUNT float(" + Util::to_string( to_U32( Config::PlanarFilter::LEVEL_COUNT ) ) + ")" );
        AppendToShaderHeader( ShaderType::COUNT, "#define PLANAR_FILTER_MIN_ROUGHNESS " + Util::to_string( Config::PlanarFilter::MIN_ROUGHNESS ) + "f" );
        AppendToShaderHeader( ShaderType::COUNT, "#define PLANAR_FILTER_MAX_ROUGHNESS " + Util::to_string( Config::PlanarFilter::MAX_ROUGHNESS ) + "f" );
        AppendToShaderHeader( ShaderType::COUNT, "#define PLANAR_FILTER_FADE_START " + Util::to_string( Config::PlanarFilter::FADE_START ) + "f" );
        AppendToShaderHeader( ShaderType::COUNT, Util::StringFormat( "#define PLANAR_FILTER_MAX_SHARPNESS {:.3f}f", Config::PlanarFilter::MAX_CONTACT_SHARPNESS ) );
        AppendToShaderHeader( ShaderType::COUNT, "#define PLANAR_REFLECTION_SHIFT_SCALE " + Util::to_string( Config::PlanarFilter::SHIFT_SCALE ) + "f" );
        AppendToShaderHeader( ShaderType::COUNT, "#define PLANAR_REFLECTION_MAX_SHIFT " + Util::to_string( Config::PlanarFilter::MAX_SHIFT ) + "f" );
        AppendToShaderHeader( ShaderType::COUNT, "#define WORLD_AO_LEVEL_COUNT " + Util::to_string( Config::Lighting::WORLD_AO_LEVEL_COUNT ) );
        AppendToShaderHeader( ShaderType::COUNT, "#define WORLD_AO_RESOLUTION " + Util::to_string( Config::Lighting::WORLD_AO_RESOLUTION ) );
        AppendToShaderHeader( ShaderType::COUNT, Util::StringFormat( "#define CLOUD_PATTERN_PERIOD {:.1f}f", Config::Sky::CLOUD_PATTERN_PERIOD_METRES ) );
        AppendToShaderHeader( ShaderType::COUNT, Util::StringFormat( "#define CLOUD_HORIZON_FADE_HEIGHT {:.3f}f", Config::Sky::CLOUD_HORIZON_FADE_HEIGHT ) );
        AppendToShaderHeader( ShaderType::COUNT, Util::StringFormat( "#define CLOUD_SHADOW_FADE_METRES {:.1f}f", Config::Sky::CLOUD_SHADOW_FADE_METRES ) );
        AppendToShaderHeader( ShaderType::COUNT, Util::StringFormat( "#define CLOUD_SHADOW_REFERENCE_METRES {:.1f}f", Config::Sky::CLOUD_SHADOW_REFERENCE_METRES ) );
        if ( !config.rendering.shadowMapping.enabled )
        {
            AppendToShaderHeader( ShaderType::FRAGMENT, "#define DISABLE_WORLD_AO" );
        }
        AppendToShaderHeader( ShaderType::COUNT, "#define MAX_LIGHTS " + Util::to_string( Config::Lighting::MAX_ACTIVE_LIGHTS_PER_FRAME ) );
        AppendToShaderHeader( ShaderType::COUNT, "#define MAX_CONCURRENT_MATERIALS " + Util::to_string( Config::MAX_CONCURRENT_MATERIALS ) );
        AppendToShaderHeader( ShaderType::COUNT, "#define MAX_CLIP_PLANES " + Util::to_string( Config::MAX_CLIP_DISTANCES ) );
        AppendToShaderHeader( ShaderType::COUNT, "#define MAX_CULL_DISTANCES " + Util::to_string( Config::MAX_CULL_DISTANCES ) );
        AppendToShaderHeader( ShaderType::COUNT, "#define TARGET_ACCUMULATION " + Util::to_string( to_base( GFXDevice::ScreenTargets::ACCUMULATION ) ) );
        AppendToShaderHeader( ShaderType::COUNT, "#define TARGET_ALBEDO " + Util::to_string( to_base( GFXDevice::ScreenTargets::ALBEDO ) ) );
        AppendToShaderHeader( ShaderType::COUNT, "#define TARGET_VELOCITY " + Util::to_string( to_base( GFXDevice::ScreenTargets::VELOCITY ) ) );
        AppendToShaderHeader( ShaderType::COUNT, "#define TARGET_NORMALS " + Util::to_string( to_base( GFXDevice::ScreenTargets::NORMALS ) ) );
        AppendToShaderHeader( ShaderType::COUNT, "#define TARGET_REVEALAGE " + Util::to_string( to_base( GFXDevice::ScreenTargets::REVEALAGE ) ) );
        AppendToShaderHeader( ShaderType::COUNT, "#define TARGET_MODULATE " + Util::to_string( to_base( GFXDevice::ScreenTargets::MODULATE ) ) );
        AppendToShaderHeader( ShaderType::COUNT, "#define CLUSTERS_X_THREADS " + Util::to_string( Config::Lighting::ClusteredForward::CLUSTERS_X_THREADS ) );
        AppendToShaderHeader( ShaderType::COUNT, "#define CLUSTERS_Y_THREADS " + Util::to_string( Config::Lighting::ClusteredForward::CLUSTERS_Y_THREADS ) );
        AppendToShaderHeader( ShaderType::COUNT, "#define CLUSTERS_Z_THREADS " + Util::to_string( Config::Lighting::ClusteredForward::CLUSTERS_Z_THREADS ) );
        AppendToShaderHeader( ShaderType::COUNT, "#define CLUSTERS_X " + Util::to_string( Config::Lighting::ClusteredForward::CLUSTERS_X ) );
        AppendToShaderHeader( ShaderType::COUNT, "#define CLUSTERS_Y " + Util::to_string( Config::Lighting::ClusteredForward::CLUSTERS_Y ) );
        AppendToShaderHeader( ShaderType::COUNT, "#define CLUSTERS_Z " + Util::to_string( Config::Lighting::ClusteredForward::CLUSTERS_Z ) );
        AppendToShaderHeader( ShaderType::COUNT, "#define SKY_LIGHT_LAYER_IDX " + Util::to_string( SceneEnvironmentProbePool::SkyProbeLayerIndex() ) );
        AppendToShaderHeader( ShaderType::COUNT, "#define MAX_LIGHTS_PER_CLUSTER " + Util::to_string( config.rendering.numLightsPerCluster ) );
        AppendToShaderHeader( ShaderType::COUNT, "#define MAX_DECALS_PER_CLUSTER " + Util::to_string( config.rendering.decals.enabled ? to_U32( config.rendering.decals.decalsPerCluster ) : 0u ) );
        AppendToShaderHeader( ShaderType::COUNT, "#define MAX_ACTIVE_DECALS " + Util::to_string( Config::Decals::MAX_ACTIVE_DECALS ) );
        AppendToShaderHeader( ShaderType::COUNT, "#define MAX_DECAL_DEFINITIONS " + Util::to_string( Config::Decals::MAX_DECAL_DEFINITIONS ) );
        AppendToShaderHeader( ShaderType::COUNT, "#define DECAL_SUBTILES " + Util::to_string( Config::Decals::SUBTILES_PER_AXIS ) );
        AppendToShaderHeader( ShaderType::COUNT, "#define DECAL_CULL_BATCH_SIZE " + Util::to_string( Config::Decals::CULL_BATCH_SIZE ) );
        AppendToShaderHeader( ShaderType::COUNT, "#define REFLECTION_PROBE_RESOLUTION " + Util::to_string( reflectionProbeRes ) );
        AppendToShaderHeader( ShaderType::COUNT, "#define REFLECTION_PROBE_MIP_COUNT " + Util::to_string( SceneEnvironmentProbePool::RoughnessMipCount( reflectionProbeRes ) ) );

        AppendResourceBindingSlots( renderingAPI == RenderAPI::OpenGL );

        for ( U8 i = 0u; i < to_base( TextureOperation::COUNT ); ++i )
        {
            AppendToShaderHeader( ShaderType::COUNT, Util::StringFormat( "#define TEX_{} {}", TypeUtil::TextureOperationToString( static_cast<TextureOperation>(i) ), i ).c_str() );
        }
        AppendToShaderHeader( ShaderType::COUNT, Util::StringFormat( "#define WORLD_X_AXIS vec3({:1.1f},{:1.1f},{:1.1f})", WORLD_X_AXIS.x, WORLD_X_AXIS.y, WORLD_X_AXIS.z ) );
        AppendToShaderHeader( ShaderType::COUNT, Util::StringFormat( "#define WORLD_Y_AXIS vec3({:1.1f},{:1.1f},{:1.1f})", WORLD_Y_AXIS.x, WORLD_Y_AXIS.y, WORLD_Y_AXIS.z ) );
        AppendToShaderHeader( ShaderType::COUNT, Util::StringFormat( "#define WORLD_Z_AXIS vec3({:1.1f},{:1.1f},{:1.1f})", WORLD_Z_AXIS.x, WORLD_Z_AXIS.y, WORLD_Z_AXIS.z ) );
        AppendToShaderHeader( ShaderType::COUNT, "#define M_LUMA_VEC vec3(0.2126f, 0.7152f, 0.0722f)");
        AppendToShaderHeader( ShaderType::COUNT, "#define GET_LUMA_VEC3(X) dot(X, M_LUMA_VEC)");
        AppendToShaderHeader( ShaderType::COUNT, "#define M_EPSILON 1e-5f" );
        AppendToShaderHeader( ShaderType::COUNT, "#define M_PI 3.14159265358979323846" );
        AppendToShaderHeader( ShaderType::COUNT, "#define M_PI_DIV_2 1.57079632679489661923" );
        AppendToShaderHeader( ShaderType::COUNT, "#define INV_M_PI 0.31830988618379067153" );
        AppendToShaderHeader( ShaderType::COUNT, "#define TWO_M_PI 6.28318530717958647692" );
        AppendToShaderHeader( ShaderType::COUNT, "#define EULER_CONST 2.71828182845904523536" );

        AppendToShaderHeader( ShaderType::COUNT, "#define ACCESS_RW" );
        AppendToShaderHeader( ShaderType::COUNT, "#define ACCESS_R readonly" );
        AppendToShaderHeader( ShaderType::COUNT, "#define ACCESS_W writeonly" );

        AppendToShaderHeader( ShaderType::VERTEX, "#define COMP_ONLY_W readonly" );
        AppendToShaderHeader( ShaderType::VERTEX, "#define COMP_ONLY_R" );
        AppendToShaderHeader( ShaderType::VERTEX, "#define COMP_ONLY_RW readonly" );
        AppendToShaderHeader( ShaderType::TESSELLATION_CTRL, "#define COMP_ONLY_W readonly" );
        AppendToShaderHeader( ShaderType::TESSELLATION_CTRL, "#define COMP_ONLY_R" );
        AppendToShaderHeader( ShaderType::TESSELLATION_CTRL, "#define COMP_ONLY_RW readonly" );
        AppendToShaderHeader( ShaderType::TESSELLATION_EVAL, "#define COMP_ONLY_W readonly" );
        AppendToShaderHeader( ShaderType::TESSELLATION_EVAL, "#define COMP_ONLY_R" );
        AppendToShaderHeader( ShaderType::TESSELLATION_EVAL, "#define COMP_ONLY_RW readonly" );
        AppendToShaderHeader( ShaderType::GEOMETRY, "#define COMP_ONLY_W readonly" );
        AppendToShaderHeader( ShaderType::GEOMETRY, "#define COMP_ONLY_R" );
        AppendToShaderHeader( ShaderType::GEOMETRY, "#define COMP_ONLY_RW readonly" );
        AppendToShaderHeader( ShaderType::FRAGMENT, "#define COMP_ONLY_W readonly" );
        AppendToShaderHeader( ShaderType::FRAGMENT, "#define COMP_ONLY_R" );
        AppendToShaderHeader( ShaderType::FRAGMENT, "#define COMP_ONLY_RW readonly" );

        AppendToShaderHeader( ShaderType::COMPUTE, "#define COMP_ONLY_W ACCESS_W" );
        AppendToShaderHeader( ShaderType::COMPUTE, "#define COMP_ONLY_R ACCESS_R" );
        AppendToShaderHeader( ShaderType::COMPUTE, "#define COMP_ONLY_RW ACCESS_RW" );

        AppendToShaderHeader( ShaderType::COUNT, "#define AND(a, b) ((a) * (b))" );
        AppendToShaderHeader( ShaderType::COUNT, "#define OR(a, b) min((a) + (b), 1.f)" );

        AppendToShaderHeader( ShaderType::COUNT, "#define XOR(a, b) (((a) + (b)) % 2)" );
        AppendToShaderHeader( ShaderType::COUNT, "#define NOT(X) (1.f - (X))" );
        AppendToShaderHeader( ShaderType::COUNT, "#define Squared(X) ((X) * (X))" );
        AppendToShaderHeader( ShaderType::COUNT, "#define Round(X) floor((X) + .5f)" );
        AppendToShaderHeader( ShaderType::COUNT, "#define Saturate(X) clamp(X, 0, 1)" );
        AppendToShaderHeader( ShaderType::COUNT, "#define Mad(a, b, c) ((a) * (b) + (c))" );

        AppendToShaderHeader( ShaderType::COUNT, "#define GLOBAL_WATER_BODIES_COUNT " + Util::to_string( GLOBAL_WATER_BODIES_COUNT ) );
        AppendToShaderHeader( ShaderType::COUNT, "#define GLOBAL_PROBE_COUNT " + Util::to_string( GLOBAL_PROBE_COUNT ) );
        AppendToShaderHeader( ShaderType::COUNT, "#define MATERIAL_TEXTURE_COUNT 16" );

        AppendToShaderHeader( ShaderType::VERTEX, "#define MAX_BONE_COUNT_PER_NODE " + Util::to_string( Config::MAX_BONE_COUNT_PER_NODE ) );
        AppendToShaderHeader( ShaderType::VERTEX, "#define ATTRIB_POSITION " + Util::to_string( to_base( AttribLocation::POSITION ) ) );
        AppendToShaderHeader( ShaderType::VERTEX, "#define ATTRIB_TEXCOORD " + Util::to_string( to_base( AttribLocation::TEXCOORD ) ) );
        AppendToShaderHeader( ShaderType::VERTEX, "#define ATTRIB_NORMAL " + Util::to_string( to_base( AttribLocation::NORMAL ) ) );
        AppendToShaderHeader( ShaderType::VERTEX, "#define ATTRIB_TANGENT " + Util::to_string( to_base( AttribLocation::TANGENT ) ) );
        AppendToShaderHeader( ShaderType::VERTEX, "#define ATTRIB_COLOR " + Util::to_string( to_base( AttribLocation::COLOR ) ) );
        AppendToShaderHeader( ShaderType::VERTEX, "#define ATTRIB_BONE_WEIGHT " + Util::to_string( to_base( AttribLocation::BONE_WEIGHT ) ) );
        AppendToShaderHeader( ShaderType::VERTEX, "#define ATTRIB_BONE_INDICE " + Util::to_string( to_base( AttribLocation::BONE_INDICE ) ) );
        AppendToShaderHeader( ShaderType::VERTEX, "#define ATTRIB_WIDTH " + Util::to_string( to_base( AttribLocation::WIDTH ) ) );
        AppendToShaderHeader( ShaderType::VERTEX, "#define ATTRIB_GENERIC " + Util::to_string( to_base( AttribLocation::GENERIC ) ) );
        AppendToShaderHeader( ShaderType::VERTEX, "#define ATTRIB_TEXCOORD1 " + Util::to_string( to_base( AttribLocation::TEXCOORD1 ) ) );
        AppendToShaderHeader( ShaderType::COUNT,  "#define ATTRIB_FREE_START 12" );
        for ( U8 slot = 0u; slot < to_U8( TextureSlot::COUNT ); ++slot )
        {
            AppendToShaderHeader( ShaderType::FRAGMENT, Util::StringFormat( "#define TEXTURE_SLOT_{} {}u", Names::textureSlot[slot], slot ) );
        }
        AppendToShaderHeader( ShaderType::FRAGMENT, Util::StringFormat( "#define MATERIAL_EXTENSION_DIELECTRIC_SPECULAR {}u", to_base( MaterialExtensions::Feature::DIELECTRIC_SPECULAR ) ) );
        AppendToShaderHeader( ShaderType::FRAGMENT, Util::StringFormat( "#define MATERIAL_EXTENSION_TRANSMISSION {}u", to_base( MaterialExtensions::Feature::TRANSMISSION ) ) );
        AppendToShaderHeader( ShaderType::FRAGMENT, "#define SPECULAR_AA_PIXEL_VARIANCE " + Util::to_string( Config::SPECULAR_AA_PIXEL_VARIANCE ) );
        AppendToShaderHeader( ShaderType::FRAGMENT, "#define SPECULAR_AA_MAX_KERNEL " + Util::to_string( Config::SPECULAR_AA_MAX_KERNEL ) );

        const string interfaceLocationString = "layout(location = 0) ";

        for ( U8 i = 0u; i < to_U8( ShadingMode::COUNT ) + 1u; ++i )
        {
            const ShadingMode mode = static_cast<ShadingMode>(i);
            AppendToShaderHeader( ShaderType::FRAGMENT, Util::StringFormat( "#define SHADING_{} {}", TypeUtil::ShadingModeToString( mode ), i ) );
        }

        AppendToShaderHeader( ShaderType::FRAGMENT, Util::StringFormat( "#define SHADING_COUNT {}", to_base( ShadingMode::COUNT ) ) );

        Str<256> dataViewTest = "#define DEBUG_ENCODES_DATA(V) (false";
        for ( U8 i = 0u; i < to_U8( MaterialDebugFlag::COUNT ) + 1u; ++i )
        {
            const MaterialDebugFlag flag = static_cast<MaterialDebugFlag>(i);
            AppendToShaderHeader( ShaderType::FRAGMENT, Util::StringFormat( "#define DEBUG_{} {}", TypeUtil::MaterialDebugFlagToString( flag ), i ) );
            if ( DebugViewEncodesData( flag ) )
            {
                dataViewTest.append( " || (V) == DEBUG_" );
                dataViewTest.append( TypeUtil::MaterialDebugFlagToString( flag ) );
            }
        }
        dataViewTest.append( ")" );
        AppendToShaderHeader( ShaderType::FRAGMENT, dataViewTest.c_str() );

        AppendToShaderHeader( ShaderType::COUNT, "#if defined(PRE_PASS) || defined(SHADOW_PASS)" );
        AppendToShaderHeader( ShaderType::COUNT, "#   define DEPTH_PASS" );
        AppendToShaderHeader( ShaderType::COUNT, "#endif //PRE_PASS || SHADOW_PASS" );

        AppendToShaderHeader( ShaderType::COUNT, "#if defined(COMPUTE_TBN) && !defined(ENABLE_TBN)" );
        AppendToShaderHeader( ShaderType::COUNT, "#   define ENABLE_TBN" );
        AppendToShaderHeader( ShaderType::COUNT, "#endif //COMPUTE_TBN && !ENABLE_TBN" );

        // A material asks for occlusion of its indirect light from its vertex stage with USE_VERTEX_OCCLUSION. Only lit
        // passes carry it.
        AppendToShaderHeader( ShaderType::COUNT, "#if defined(USE_VERTEX_OCCLUSION) && !defined(DEPTH_PASS)" );
        AppendToShaderHeader( ShaderType::COUNT, "#   define ENABLE_VERTEX_OCCLUSION" );
        AppendToShaderHeader( ShaderType::COUNT, "#endif //USE_VERTEX_OCCLUSION && !DEPTH_PASS" );

        // A material whose thin surfaces pass light through asks for it with USE_VERTEX_TRANSMISSION and gives the share
        // from its vertex stage. Only lit passes carry it.
        AppendToShaderHeader( ShaderType::COUNT, "#if defined(USE_VERTEX_TRANSMISSION) && !defined(DEPTH_PASS)" );
        AppendToShaderHeader( ShaderType::COUNT, "#   define ENABLE_VERTEX_TRANSMISSION" );
        AppendToShaderHeader( ShaderType::COUNT, "#endif //USE_VERTEX_TRANSMISSION && !DEPTH_PASS" );
        AppendToShaderHeader( ShaderType::COUNT, "#if defined(USE_VERTEX_TINT) && !defined(DEPTH_PASS)" );
        AppendToShaderHeader( ShaderType::COUNT, "#   define ENABLE_VERTEX_TINT" );
        AppendToShaderHeader( ShaderType::COUNT, "#endif //USE_VERTEX_TINT && !DEPTH_PASS" );
        // The depth pass writes the normal and roughness of what lies on the surface, so it needs the position too
        AppendToShaderHeader( ShaderType::COUNT, "#if defined(USE_ANCHORED_POSITION) && !defined(SHADOW_PASS)" );
        AppendToShaderHeader( ShaderType::COUNT, "#   define ENABLE_ANCHORED_POSITION" );
        AppendToShaderHeader( ShaderType::COUNT, "#endif //USE_ANCHORED_POSITION && !SHADOW_PASS" );

        AppendToShaderHeader( ShaderType::GEOMETRY, "#if !defined(INPUT_PRIMITIVE_SIZE)" );
        AppendToShaderHeader( ShaderType::GEOMETRY, "#   define INPUT_PRIMITIVE_SIZE 1" );
        AppendToShaderHeader( ShaderType::GEOMETRY, "#endif //!INPUT_PRIMITIVE_SIZE" );

        AppendToShaderHeader( ShaderType::TESSELLATION_CTRL, "#if !defined(TESSELLATION_OUTPUT_VERTICES)" );
        AppendToShaderHeader( ShaderType::TESSELLATION_CTRL, "#   define TESSELLATION_OUTPUT_VERTICES 4" );
        AppendToShaderHeader( ShaderType::TESSELLATION_CTRL, "#endif //!TESSELLATION_OUTPUT_VERTICES" );

        // Vertex shader output
        AppendToShaderHeader( ShaderType::VERTEX, interfaceLocationString + "out Data {" );
        addVaryings( ShaderType::VERTEX );
        AppendToShaderHeader( ShaderType::VERTEX, "} _out;\n" );

        // Tessellation Control shader input
        AppendToShaderHeader( ShaderType::TESSELLATION_CTRL, interfaceLocationString + "in Data {" );
        addVaryings( ShaderType::TESSELLATION_CTRL );
        AppendToShaderHeader( ShaderType::TESSELLATION_CTRL, "} _in[gl_MaxPatchVertices];\n" );

        // Tessellation Control shader output
        AppendToShaderHeader( ShaderType::TESSELLATION_CTRL, interfaceLocationString + "out Data {" );
        addVaryings( ShaderType::TESSELLATION_CTRL );
        AppendToShaderHeader( ShaderType::TESSELLATION_CTRL, "} _out[TESSELLATION_OUTPUT_VERTICES];\n" );

        AppendToShaderHeader( ShaderType::TESSELLATION_CTRL, getPassData( ShaderType::TESSELLATION_CTRL ) );

        // Tessellation Eval shader input
        AppendToShaderHeader( ShaderType::TESSELLATION_EVAL, interfaceLocationString + "in Data {" );
        addVaryings( ShaderType::TESSELLATION_EVAL );
        AppendToShaderHeader( ShaderType::TESSELLATION_EVAL, "} _in[gl_MaxPatchVertices];\n" );

        // Tessellation Eval shader output
        AppendToShaderHeader( ShaderType::TESSELLATION_EVAL, interfaceLocationString + "out Data {" );
        addVaryings( ShaderType::TESSELLATION_EVAL );
        AppendToShaderHeader( ShaderType::TESSELLATION_EVAL, "} _out;\n" );

        AppendToShaderHeader( ShaderType::TESSELLATION_EVAL, getPassData( ShaderType::TESSELLATION_EVAL ) );

        // Geometry shader input
        AppendToShaderHeader( ShaderType::GEOMETRY, interfaceLocationString + "in Data {" );
        addVaryings( ShaderType::GEOMETRY );
        AppendToShaderHeader( ShaderType::GEOMETRY, "} _in[INPUT_PRIMITIVE_SIZE];\n" );

        // Geometry shader output
        AppendToShaderHeader( ShaderType::GEOMETRY, interfaceLocationString + "out Data {" );
        addVaryings( ShaderType::GEOMETRY );
        AppendToShaderHeader( ShaderType::GEOMETRY, "} _out;\n" );

        AppendToShaderHeader( ShaderType::GEOMETRY, getPassData( ShaderType::GEOMETRY ) );

        // Fragment shader input
        AppendToShaderHeader( ShaderType::FRAGMENT, interfaceLocationString + "in Data {" );
        addVaryings( ShaderType::FRAGMENT );
        AppendToShaderHeader( ShaderType::FRAGMENT, "} _in;\n" );

        AppendToShaderHeader( ShaderType::VERTEX, "#define VAR _out" );
        AppendToShaderHeader( ShaderType::TESSELLATION_CTRL, "#define VAR _in[gl_InvocationID]" );
        AppendToShaderHeader( ShaderType::TESSELLATION_EVAL, "#define VAR _in[0]" );
        AppendToShaderHeader( ShaderType::GEOMETRY, "#define VAR _in" );
        AppendToShaderHeader( ShaderType::FRAGMENT, "#define VAR _in" );

        AppendToShaderHeader( ShaderType::COUNT, "___CUSTOM_UNIFORMS___" );
        AppendToShaderHeader( ShaderType::COUNT, "___PUSH_CONSTANTS_DEFINE___" );

        s_generatedHeaderHash.store( generatedHeaderHash );

        return glswState == 1;
    }

    bool ShaderProgram::InitShaderThread( const RenderAPI renderingAPI, const Configuration& config )
    {
        Preprocessor::OnThreadCreated();
        return InitGLSW( renderingAPI, config );
    }

    ShaderModuleDescriptor::ShaderModuleDescriptor( ShaderType type, const Str<64>& file, const Str<64>& variant )
        : _sourceFile( file ), _variant( variant ), _moduleType( type )
    {
    }

    std::atomic_bool ShaderModule::s_modulesRemoved;
    SharedMutex ShaderModule::s_shaderNameLock;
    NO_DESTROY ShaderModule::ShaderMap ShaderModule::s_shaderNameMap;
    NO_DESTROY vector<ShaderModule_uptr> ShaderModule::s_retiredModules;

    void ShaderModule::Idle( const bool fast )
    {
        if ( fast )
        {
            NOP();
            return;
        }

        bool expected = true;
        if ( s_modulesRemoved.compare_exchange_strong(expected, false) )
        {
            LockGuard<SharedMutex> w_lock( s_shaderNameLock );
            dvd_erase_if( s_retiredModules,
                          []( const ShaderModule_uptr& module )
                          {
                              LockGuard<Mutex> parentLock( module->_parentLock );
                              return module->_parents.empty();
                          } );

            for ( auto it = s_shaderNameMap.begin(); it != s_shaderNameMap.end(); )
            {
                ShaderModule* shaderModule = it->second.get();
                if ( !shaderModule->_inUse && shaderModule->_lastUsedFrame + MAX_FRAME_LIFETIME < GFXDevice::FrameCount() )
                {
                    Console::warnfn(LOCALE_STR("SHADER_MODULE_EXPIRED"), shaderModule->_name.c_str());
                    it = s_shaderNameMap.erase(it);
                }
                else
                {
                    ++it;
                }
            }
        }
    }

    void ShaderModule::InitStaticData()
    {
        NOP();
    }

    void ShaderModule::DestroyStaticData()
    {
        LockGuard<SharedMutex> w_lock( s_shaderNameLock );
        s_shaderNameMap.clear();
        s_retiredModules.clear();
    }

    ShaderModule* ShaderModule::StoreLocked( const U64 nameHash, ShaderModule_uptr&& module )
    {
        ShaderModule_uptr& slot = s_shaderNameMap[nameHash];
        if ( slot != nullptr )
        {
            module->_generation = slot->_generation + 1u;
            s_retiredModules.push_back( MOV( slot ) );
            s_modulesRemoved.store( true );
        }

        slot = MOV( module );
        return slot.get();
    }

    ShaderModule* ShaderModule::GetShader( const std::string_view name )
    {
        SharedLock<SharedMutex> r_lock( s_shaderNameLock );
        return GetShaderLocked( name );
    }

    ShaderModule* ShaderModule::GetShaderLocked( const std::string_view name )
    {
        const ShaderMap::iterator it = s_shaderNameMap.find( _ID( name ) );
        if ( it != std::end( s_shaderNameMap ) )
        {
            return it->second.get();
        }

        return nullptr;
    }

    ShaderModule::ShaderModule( GFXDevice& context, const std::string_view name )
        : GUIDWrapper()
        , GraphicsResource( context, Type::SHADER, getGUID(), _ID( name ) )
        , _name( name )
    {
    }

    ShaderModule::~ShaderModule()
    {
    }

    void ShaderModule::registerParent( ShaderProgram* parent )
    {
        DIVIDE_ASSERT(parent != nullptr);

        LockGuard<Mutex> w_lock(_parentLock);
        for ( ShaderProgram* it : _parents )
        {
            if ( it->getGUID() == parent->getGUID() )
            {
                return;
            }
        }

        _parents.push_back(parent);
        _inUse = true;
    }

    void ShaderModule::deregisterParent( ShaderProgram* parent )
    {
        DIVIDE_ASSERT( parent != nullptr );

        const I64 targetGUID = parent->getGUID();
        LockGuard<Mutex> w_lock( _parentLock );
        if ( dvd_erase_if( _parents,
                           [targetGUID]( ShaderProgram* it )
                           {
                               return it->getGUID() == targetGUID;
                           } ) )
        {
            if ( _parents.empty() )
            {
                _inUse = false;
                _lastUsedFrame = GFXDevice::FrameCount();
                s_modulesRemoved.store(true);
            }
        }
    }

    ShaderProgram::ShaderProgram( PlatformContext& context, const ResourceDescriptor<ShaderProgram>& descriptor )
        : CachedResource( descriptor, "ShaderProgram" )
        , GraphicsResource( context.gfx(), Type::SHADER_PROGRAM, getGUID(), _ID( resourceName() ) )
        , _highPriority( descriptor.flag() )
        , _descriptor( descriptor._propertyDescriptor )
    {
        if ( assetName().empty() )
        {
            assetName( resourceName() );
        }

        if ( assetLocation().empty() )
        {
            assetLocation( Paths::g_shadersLocation );
        }

        DIVIDE_ASSERT ( !assetName().empty() );
        _useShaderCache = _descriptor._useShaderCache;
        s_shaderCount.fetch_add( 1, std::memory_order_relaxed );
    }

    ShaderProgram::~ShaderProgram()
    {
        Console::d_printfn( LOCALE_STR( "SHADER_PROGRAM_REMOVE" ), resourceName().c_str() );
        s_shaderCount.fetch_sub( 1, std::memory_order_relaxed );
    }

    bool ShaderProgram::load( PlatformContext& context )
    {
        PROFILE_SCOPE_AUTO( Profiler::Category::Streaming );

        hashMap<U64, PerFileShaderData> loadDataByFile{};
        if ( loadInternal( loadDataByFile, false ))
        {
            Warmup::GetCounters().programLoaded();
            return CachedResource::load( context );
        }

        return false;
    }

    bool ShaderProgram::postLoad()
    {
        RegisterShaderProgram( this );
        return CachedResource::postLoad();
    }

    bool ShaderProgram::unload()
    {
        // Our GPU Arena will clean up the memory, but we should still destroy these
        _uniformBlockBuffers.clear();
        DIVIDE_EXPECTED_CALL( UnregisterShaderProgram( this ) );

        return true;
    }

    /// Rebuild the specified shader stages from source code
    bool ShaderProgram::recompile( bool& skipped )
    {
        PROFILE_SCOPE_AUTO( Profiler::Category::Graphics );

        skipped = true;
        if ( getState() == ResourceState::RES_LOADED )
        {
            if ( validatePreBind(_context.context().config(), false ) != ShaderResult::OK )
            {
                return false;
            }

            skipped = false;
            hashMap<U64, PerFileShaderData> loadDataByFile{};
            return loadInternal( loadDataByFile, true );
        }

        return false;
    }

    ShaderResult ShaderProgram::validatePreBind( [[maybe_unused]] const Configuration& config, [[maybe_unused]] const bool rebind)
    {
        return ShaderResult::OK;
    }

    void ShaderProgram::OnThreadCreated( const GFXDevice& gfx, [[maybe_unused]] const size_t threadIndex, [[maybe_unused]] const std::thread::id& threadID )
    {
        DIVIDE_EXPECTED_CALL( InitShaderThread( gfx.renderAPI(), gfx.context().config() ) );
    }

    void ShaderProgram::Idle( [[maybe_unused]] PlatformContext& platformContext, const bool fast )
    {
        PROFILE_SCOPE_AUTO( Profiler::Category::Graphics );

        ShaderModule::Idle( fast );

        if ( s_queuedRecompileCount.load( std::memory_order_acquire ) == 0u )
        {
            return;
        }

        ShaderQueueEntry entry{};
        {
            LockGuard<Mutex> lock( s_recompileQueueLock );
            if ( !s_recompileFailedQueue.empty() )
            {
                ShaderQueueEntry& failedEntry = s_recompileFailedQueue.top();
                if ( failedEntry._queueDelay > 0u )
                {
                    --failedEntry._queueDelay;
                }
                else
                {
                    s_recompileQueue.push( failedEntry );
                    s_recompileFailedQueue.pop();
                }
            }

            if ( s_recompileQueue.empty() )
            {
                UpdateQueuedRecompileCount();
                return;
            }

            entry = s_recompileQueue.top();
            s_recompileQueue.pop();
            EraseQueued( s_recompileFailedQueue, entry._program );
            UpdateQueuedRecompileCount();
        }

        Handle<ShaderProgram> programRef = RetainRegisteredProgram( entry._program );
        if ( programRef == INVALID_HANDLE<ShaderProgram> )
        {
            return;
        }

        const bool recompiled = entry._program->recompile();
        if ( !recompiled )
        {
            Console::errorfn( LOCALE_STR( "ERROR_SHADER_RECOMPILE_FAILED" ), entry._program->resourceName().c_str() );

            // We can delay a recomputation up to an interval of a minute
            if ( entry._queueDelayHighWaterMark < Config::TARGET_FRAME_RATE * 60)
            {
                entry._queueDelayHighWaterMark += 1u;
                entry._queueDelay = entry._queueDelayHighWaterMark;
            }
        }

        if ( !recompiled )
        {
            LockGuard<Mutex> lock( s_recompileQueueLock );
            s_recompileFailedQueue.push( entry );
            UpdateQueuedRecompileCount();
        }

        // If this was the last reference, unloading the program drops the retry queued above
        DestroyResource( programRef );
    }

    Handle<ShaderProgram> ShaderProgram::RetainRegisteredProgram( const ShaderProgram* program )
    {
        Handle<ShaderProgram> programRef = INVALID_HANDLE<ShaderProgram>;
        {
            // Unloading unregisters the program under the exclusive lock, so it stays alive while this shared lock is held
            SharedLock<SharedMutex> lock( s_programLock );
            if ( eastl::find( s_shaderPrograms.begin(), s_shaderPrograms.end(), program ) != s_shaderPrograms.end() )
            {
                programRef = ResourceCache::RetainResource<ShaderProgram>( program );
            }
        }

        return programRef;
    }

    void ShaderProgram::EraseQueued( ShaderQueue& queue, const ShaderProgram* program )
    {
        auto& entries = queue.get_container();
        entries.erase( eastl::remove_if( entries.begin(), entries.end(),
                                         [program]( const ShaderQueueEntry& entry )
                                         {
                                             return entry._program == program;
                                         } ),
                       entries.end() );
    }

    void ShaderProgram::UpdateQueuedRecompileCount()
    {
        s_queuedRecompileCount.store( s_recompileQueue.size() + s_recompileFailedQueue.size(), std::memory_order_release );
    }

    void ShaderProgram::QueueRecompile( ShaderProgram* program )
    {
        LockGuard<Mutex> lock( s_recompileQueueLock );
        EraseQueued( s_recompileFailedQueue, program );
        bool alreadyQueued = false;
        for ( const ShaderQueueEntry& entry : s_recompileQueue.get_container() )
        {
            if ( entry._program == program )
            {
                alreadyQueued = true;
                break;
            }
        }
        if ( !alreadyQueued )
        {
            s_recompileQueue.push( ShaderQueueEntry{ ._program = program } );
        }
        UpdateQueuedRecompileCount();
    }

    void ShaderProgram::DropQueuedRecompiles( const ShaderProgram* program )
    {
        LockGuard<Mutex> lock( s_recompileQueueLock );
        EraseQueued( s_recompileQueue, program );
        EraseQueued( s_recompileFailedQueue, program );
        UpdateQueuedRecompileCount();
    }

    void ShaderProgram::InitStaticData()
    {
        ShaderModule::InitStaticData();
    }

    void ShaderProgram::DestroyStaticData()
    {
        ShaderModule::DestroyStaticData();
    }

    /// Calling this will force a recompilation of all shader stages for the program that matches the name specified
    bool ShaderProgram::RecompileShaderProgram( const std::string_view name )
    {
        bool state = false;

        SharedLock<SharedMutex> lock( s_programLock );

        for ( ShaderProgram* program : s_shaderPrograms )
        {
            if ( program == nullptr )
            {
                continue;
            }

            const string shaderName{ program->resourceName().c_str() };
            // Check if the name matches any of the program's name components
            if ( shaderName.find( name ) != Str<256>::npos || shaderName.compare( name ) == 0 )
            {
                // We process every partial match. So add it to the recompilation queue
                QueueRecompile( program );
                state = true;
            }
        }
        if ( !state )
        {
            Console::errorfn( LOCALE_STR( "ERROR_RECOMPILE_NOT_FOUND" ), name );
        }

        return state;
    }

    ErrorCode ShaderProgram::OnStartup( PlatformContext& context )
    {
        s_bindingSlots = {};

        if constexpr ( !Config::Build::IS_SHIPPING_BUILD )
        {
            FileWatcher& watcher = FileWatcherManager::allocateWatcher();
            s_shaderFileWatcherID = watcher.getGUID();
            g_sFileWatcherListener.addIgnoredEndCharacter( '~' );
            g_sFileWatcherListener.addIgnoredExtension( "tmp" );

            const vector<ResourcePath> atomLocations = GetAllAtomLocations();
            for ( const ResourcePath& loc : atomLocations )
            {
                DIVIDE_EXPECTED_CALL( createDirectory( loc ) == FileError::NONE );
                watcher().addWatch( loc.string().c_str(), &g_sFileWatcherListener );
            }
        }

        InitAtomLocations();

        const Configuration& config = context.config();
        s_useShaderCache = config.debug.cache.enabled && config.debug.cache.shaders;
        s_renderAPI = context.gfx().renderAPI();
        s_loadCachedSpirV = s_renderAPI != RenderAPI::OpenGL || config.debug.renderer.useSPIRVForOpenGL;

        ClearSourceHashes();
        if ( s_useShaderCache )
        {
            HashShaderSources();
        }

        return ErrorCode::NO_ERR;
    }

    void ShaderProgram::InitAtomLocations()
    {
        shaderAtomLocationPrefix[to_base( ShaderType::FRAGMENT )]          = Paths::Shaders::GLSL::g_fragAtomLoc;
        shaderAtomLocationPrefix[to_base( ShaderType::VERTEX )]            = Paths::Shaders::GLSL::g_vertAtomLoc;
        shaderAtomLocationPrefix[to_base( ShaderType::GEOMETRY )]          = Paths::Shaders::GLSL::g_geomAtomLoc;
        shaderAtomLocationPrefix[to_base( ShaderType::TESSELLATION_CTRL )] = Paths::Shaders::GLSL::g_tescAtomLoc;
        shaderAtomLocationPrefix[to_base( ShaderType::TESSELLATION_EVAL )] = Paths::Shaders::GLSL::g_teseAtomLoc;
        shaderAtomLocationPrefix[to_base( ShaderType::COMPUTE )]           = Paths::Shaders::GLSL::g_compAtomLoc;
        shaderAtomLocationPrefix[to_base( ShaderType::MESH )]              = Paths::Shaders::GLSL::g_meshAtomLoc;
        shaderAtomLocationPrefix[to_base( ShaderType::TASK )]              = Paths::Shaders::GLSL::g_taskAtomLoc;
        shaderAtomLocationPrefix[to_base( ShaderType::COUNT )]             = Paths::Shaders::GLSL::g_comnAtomLoc;

        shaderAtomExtensionName[to_base( ShaderType::FRAGMENT )]          = Paths::Shaders::GLSL::g_fragAtomExt;
        shaderAtomExtensionName[to_base( ShaderType::VERTEX )]            = Paths::Shaders::GLSL::g_vertAtomExt;
        shaderAtomExtensionName[to_base( ShaderType::GEOMETRY )]          = Paths::Shaders::GLSL::g_geomAtomExt;
        shaderAtomExtensionName[to_base( ShaderType::TESSELLATION_CTRL )] = Paths::Shaders::GLSL::g_tescAtomExt;
        shaderAtomExtensionName[to_base( ShaderType::TESSELLATION_EVAL )] = Paths::Shaders::GLSL::g_teseAtomExt;
        shaderAtomExtensionName[to_base( ShaderType::COMPUTE )]           = Paths::Shaders::GLSL::g_compAtomExt;
        shaderAtomExtensionName[to_base( ShaderType::MESH )]              = Paths::Shaders::GLSL::g_meshAtomExt;
        shaderAtomExtensionName[to_base( ShaderType::TASK )]              = Paths::Shaders::GLSL::g_taskAtomExt;
        shaderAtomExtensionName[to_base( ShaderType::COUNT )]             = "." + Paths::Shaders::GLSL::g_comnAtomExt;

        for ( U8 i = 0u; i < to_base( ShaderType::COUNT ) + 1; ++i )
        {
            shaderAtomExtensionHash[i] = _ID( shaderAtomExtensionName[i].c_str() );
        }
    }

    ErrorCode ShaderProgram::SubmitSetLayouts( GFXDevice& gfx )
    {
        if ( !InitShaderThread( gfx.renderAPI(), gfx.context().config() ) )
        {
            return ErrorCode::GLSL_INIT_ERROR;
        }

        SpirvHelper::Init();
        return ErrorCode::NO_ERR;
    }

    bool ShaderProgram::OnShutdown()
    {
        ClearSourceHashes();

        SpirvHelper::Finalize();

        {
            LockGuard<Mutex> lock( s_recompileQueueLock );
            s_recompileQueue.get_container().clear();
            s_recompileFailedQueue.get_container().clear();
            UpdateQueuedRecompileCount();
        }

        s_shaderPrograms.clear();
        s_lastRequestedShaderProgram = {};

        FileWatcherManager::deallocateWatcher( s_shaderFileWatcherID );
        s_shaderFileWatcherID = -1;

        s_atoms.clear();

        for ( auto& bindings : s_bindingsPerSet )
        {
            bindings.fill( {} );
        }

        return glswGetCurrentContext() == nullptr || glswShutdown() == 1;
    }


    U8 ShaderProgram::GetGLBindingForDescriptorSlot( const U8 usageIndex, const U8 slot ) noexcept
    {
        return s_bindingsPerSet[usageIndex][slot]._glBinding;
    }

    U8 ShaderProgram::GetGLBindingForDescriptorSlot( const DescriptorSetUsage usage, const U8 slot ) noexcept
    {
        return GetGLBindingForDescriptorSlot(to_base(usage), slot);
    }

    std::pair<DescriptorSetUsage, U8> ShaderProgram::GetDescriptorSlotForGLBinding( const U8 binding, const DescriptorSetBindingType type ) noexcept
    {
        //Note(Ionut): Dynamic and static buffer types are identical for binding purposes, so we can treat them as the same when searching for a match
        const auto isCompatible = [](const DescriptorSetBindingType typeA, const DescriptorSetBindingType typeB) noexcept -> bool
        {
            switch (typeA)
            {
                case DescriptorSetBindingType::UNIFORM_BUFFER_STATIC:
                case DescriptorSetBindingType::UNIFORM_BUFFER_DYNAMIC:
                    return typeB == DescriptorSetBindingType::UNIFORM_BUFFER_STATIC ||
                           typeB == DescriptorSetBindingType::UNIFORM_BUFFER_DYNAMIC;

                case DescriptorSetBindingType::SHADER_STORAGE_BUFFER_STATIC:
                case DescriptorSetBindingType::SHADER_STORAGE_BUFFER_DYNAMIC:
                    return typeB == DescriptorSetBindingType::SHADER_STORAGE_BUFFER_STATIC ||
                           typeB == DescriptorSetBindingType::SHADER_STORAGE_BUFFER_DYNAMIC;

                case DescriptorSetBindingType::COUNT:
                    DIVIDE_UNEXPECTED_CALL();

                default:
                    break;
            };

            return typeA == typeB;
        };

        for ( U8 i = 0u; i < to_base( DescriptorSetUsage::COUNT ); ++i )
        {
            const BindingsPerSetArray& bindings = s_bindingsPerSet[i];
            for ( U8 j = 0u; j < bindings.size(); ++j )
            {
                if ( bindings[j]._glBinding == binding && isCompatible(bindings[j]._type, type) )
                {
                    return { static_cast<DescriptorSetUsage>(i), j };
                }
            }
        }

        // If we didn't specify any images, we assume per-draw granularity
        return { DescriptorSetUsage::PER_DRAW, binding };
    }

    ShaderProgram::BindingSetData& ShaderProgram::GetBindingSetData() noexcept
    {
        return s_bindingsPerSet;
    }

    void ShaderProgram::RegisterSetLayoutBinding( const DescriptorSetUsage usage, const U8 slot, const DescriptorSetBindingType type, const ShaderStageVisibility visibility )
    {
        DIVIDE_GPU_ASSERT( slot < MAX_BINDINGS_PER_DESCRIPTOR_SET );

        BindingsPerSet& bindingData = s_bindingsPerSet[to_base( usage )][slot];
        DIVIDE_GPU_ASSERT( bindingData._type == DescriptorSetBindingType::COUNT, "RegisterSetLayoutBinding: descriptor slot registered twice!" );
        bindingData._type = type;
        bindingData._visibility = to_base(visibility);

        switch ( type )
        {
            case DescriptorSetBindingType::COMBINED_IMAGE_SAMPLER:
                bindingData._glBinding = s_bindingSlots._texture++;
                break;
            case DescriptorSetBindingType::IMAGE:
                bindingData._glBinding = s_bindingSlots._image++;
                break;
            case DescriptorSetBindingType::SHADER_STORAGE_BUFFER_STATIC:
            case DescriptorSetBindingType::SHADER_STORAGE_BUFFER_DYNAMIC:
                // Storage bindings are shared by all shader stages, but have a separate namespace from uniform buffers.
                bindingData._glBinding = s_bindingSlots._storageBuffer++;
                DIVIDE_GPU_ASSERT( IsStorageBindingWithinLimit( s_renderAPI, bindingData._glBinding,
                                                               GFXDevice::GetDeviceInformation()._maxSSBOBufferBindings ),
                                   "Exceeded maximum number of OpenGL storage-buffer bindings!" );
                break;
            case DescriptorSetBindingType::UNIFORM_BUFFER_STATIC:
            case DescriptorSetBindingType::UNIFORM_BUFFER_DYNAMIC:
                bindingData._glBinding = s_bindingSlots._uniformBuffer++;
                break;
            case DescriptorSetBindingType::INDIRECT_BUFFER:
                // Not a shader resource: bound to the API's indirect argument binding point instead
                DIVIDE_GPU_ASSERT( visibility == ShaderStageVisibility::NONE );
                bindingData._glBinding = INVALID_TEXTURE_BINDING;
                break;

            case DescriptorSetBindingType::COUNT:
            default:
                DIVIDE_UNEXPECTED_CALL();
        }
    }
    
    U32 ShaderProgram::GetBindingCount( const DescriptorSetUsage usage, const DescriptorSetBindingType type )
    {
        DIVIDE_ASSERT( usage != DescriptorSetUsage::COUNT );

        U32 count = 0u;
        for ( const BindingsPerSet& binding : s_bindingsPerSet[to_base( usage )] )
        {
            if ( binding._type == type )
            {
                ++count;
            }
        }

        return count;
    }

    /// Whenever a new program is created, it's registered with the manager
    void ShaderProgram::RegisterShaderProgram( ShaderProgram* shaderProgram )
    {
        DIVIDE_ASSERT( shaderProgram != nullptr );

        LockGuard<SharedMutex> lock( s_programLock );
        for ( ShaderProgram*& program : s_shaderPrograms )
        {
            if ( program == nullptr )
            {
                program = shaderProgram;
                return;
            }
        }
        s_shaderPrograms.push_back(shaderProgram);
    }

    /// Unloading/Deleting a program will unregister it from the manager
    bool ShaderProgram::UnregisterShaderProgram( ShaderProgram* shaderProgram )
    {
        DIVIDE_ASSERT( shaderProgram != nullptr );
        const I64 guid = shaderProgram->getGUID();
        bool found = false;
        {
            LockGuard<SharedMutex> lock( s_programLock );
            for ( ShaderProgram*& program : s_shaderPrograms )
            {
                if ( program != nullptr && program->getGUID() == guid)
                {
                    program = nullptr;
                    found = true;
                    break;
                }
            }
        }

        DropQueuedRecompiles( shaderProgram );
        return found;
    }

    void ShaderProgram::RebuildAllShaders()
    {
        SharedLock<SharedMutex> lock( s_programLock );
        for ( ShaderProgram* program : s_shaderPrograms )
        {
            if ( program != nullptr )
            {
                QueueRecompile( program );
            }
        }
    }

    vector<ResourcePath> ShaderProgram::GetAllAtomLocations()
    {
        NO_DESTROY static vector<ResourcePath> atomLocations;
        if ( atomLocations.empty() )
        {
            // General
            atomLocations.emplace_back( Paths::g_shadersLocation );
            // GLSL
            atomLocations.emplace_back( Paths::Shaders::GLSL::g_GLSLShaderLoc );

            atomLocations.emplace_back( Paths::Shaders::GLSL::g_comnAtomLoc );

            atomLocations.emplace_back( Paths::Shaders::GLSL::g_compAtomLoc );

            atomLocations.emplace_back( Paths::Shaders::GLSL::g_fragAtomLoc );

            atomLocations.emplace_back( Paths::Shaders::GLSL::g_geomAtomLoc );

            atomLocations.emplace_back( Paths::Shaders::GLSL::g_tescAtomLoc );

            atomLocations.emplace_back( Paths::Shaders::GLSL::g_teseAtomLoc );

            atomLocations.emplace_back( Paths::Shaders::GLSL::g_vertAtomLoc );
        }

        return atomLocations;
    }

    void ShaderProgram::PreprocessIncludes( const std::string_view name,
                                            string& sourceInOut,
                                            eastl::vector_set<U64>& foundAtomIDsInOut )
    {
        PROFILE_SCOPE( "Shader include preprocessing", Profiler::Category::Streaming );

        struct Frame
        {
            Frame( const std::string_view frameName, const string& source, const U64 atomID )
                : _name( frameName )
                , _input( source )
                , _atomID( atomID )
            {
                _output.reserve( source.size() );
            }

            string _name;
            istringstream _input;
            string _output;
            eastl::vector_set<U64> _includes;
            U64 _atomID;
            size_t _maxIncludeDepth{ 0u };
            size_t _lineNumber{ 1u };
        };

        vector<std::unique_ptr<Frame>> frames;
        frames.emplace_back( std::make_unique<Frame>( name, sourceInOut, 0u ) );
        UniqueLock<Mutex> atomLock( s_atomLock, std::defer_lock );

        // A failed include still reports every atom seen so far, including a missing one, so creating or fixing it recompiles the program
        const auto abandon = [&frames, &sourceInOut, &foundAtomIDsInOut]()
        {
            for ( const std::unique_ptr<Frame>& pending : frames )
            {
                foundAtomIDsInOut.insert( std::begin( pending->_includes ), std::end( pending->_includes ) );
            }
            sourceInOut.clear();
        };

        while ( !frames.empty() )
        {
            Frame& frame = *frames.back();
            string line;
            if ( !Util::GetLine( frame._input, line ) )
            {
                if ( frames.size() == 1u )
                {
                    foundAtomIDsInOut.insert( std::begin( frame._includes ), std::end( frame._includes ) );
                    sourceInOut = std::move( frame._output );
                    return;
                }

                if ( frame._output.empty() )
                {
                    Console::errorfn( LOCALE_STR( "ERROR_SHADER_EMPTY_SHADER_INCLUDE" ), frame._name );
                    abandon();
                    return;
                }

                ShaderAtom& atom = s_atoms[frame._atomID];
                atom._source = std::move( frame._output );
                atom._includes = std::move( frame._includes );
                atom._maxIncludeDepth = frame._maxIncludeDepth;
                frames.pop_back();

                Frame& parent = *frames.back();
                parent._includes.insert( std::begin( atom._includes ), std::end( atom._includes ) );
                parent._maxIncludeDepth = std::max( parent._maxIncludeDepth, 1u + atom._maxIncludeDepth );
                parent._output.append( atom._source );
                parent._output.append( "\n" );
                if ( frames.size() == 1u )
                {
                    atomLock.unlock();
                }
                continue;
            }

            const size_t lineNumber = frame._lineNumber++;
            constexpr std::string_view whitespace = " \t\n\r\f\v";
            std::string_view directive{ line };
            const size_t first = directive.find_first_not_of( whitespace );
            if ( first == std::string_view::npos || directive[first] != '#' )
            {
                frame._output.append( line );
                frame._output.append( "\n" );
                continue;
            }

            directive.remove_prefix( first + 1u );
            const size_t keywordStart = directive.find_first_not_of( whitespace );
            if ( keywordStart != std::string_view::npos )
            {
                directive.remove_prefix( keywordStart );
            }
            else
            {
                directive = {};
            }

            constexpr std::string_view keyword = "include";
            const bool isInclude = directive.starts_with( keyword ) &&
                                   ( directive.size() == keyword.size() ||
                                     whitespace.find( directive[keyword.size()] ) != std::string_view::npos ||
                                     directive[keyword.size()] == '"' || directive[keyword.size()] == '<' );
            if ( !isInclude )
            {
                frame._output.append( line );
                frame._output.append( "\n" );
                continue;
            }

            const auto match = ctre::match<Paths::g_includePattern>( line );
            if ( !match )
            {
                Console::errorfn( LOCALE_STR( "ERROR_SHADER_INVALID_SHADER_INCLUDE_LINE" ), frame._name, lineNumber, line );
                abandon();
                return;
            }

            const auto includeFile = Util::Trim( match.get<1>().str() );
            const size_t openDelimiter = line.find_first_of( "\"<" );
            const size_t closeDelimiter = line.find_first_of( "\">", openDelimiter + 1u );
            const size_t trailingStart = line.find_first_not_of( " \t", closeDelimiter + 1u );
            const bool blockComment = trailingStart != string::npos && line.compare( trailingStart, 2u, "/*" ) == 0;
            const size_t blockEnd = blockComment ? line.find( "*/", trailingStart + 2u ) : string::npos;
            if ( includeFile.empty() ||
                 line[closeDelimiter] != ( line[openDelimiter] == '"' ? '"' : '>' ) ||
                 ( blockComment && ( blockEnd == string::npos ||
                                     line.find_first_not_of( " \t", blockEnd + 2u ) != string::npos ) ) )
            {
                Console::errorfn( LOCALE_STR( "ERROR_SHADER_INVALID_SHADER_INCLUDE_LINE" ), frame._name, lineNumber, line );
                abandon();
                return;
            }

            ShaderType typeIndex = ShaderType::COUNT;
            bool found = false;
            const U64 extHash = _ID( Util::GetTrailingCharacters( includeFile, 4 ).c_str() );
            for ( U8 i = 0; i < to_base( ShaderType::COUNT ) + 1; ++i )
            {
                if ( extHash == shaderAtomExtensionHash[i] )
                {
                    typeIndex = static_cast<ShaderType>( i );
                    found = true;
                    break;
                }
            }
            if ( !found )
            {
                Console::errorfn( LOCALE_STR( "ERROR_SHADER_INVALID_SHADER_INCLUDE_TYPE_LINE" ), frame._name, lineNumber, includeFile );
                abandon();
                return;
            }

            const U64 atomID = _ID( includeFile.c_str() );
            for ( size_t i = 1u; i < frames.size(); ++i )
            {
                if ( frames[i]->_atomID == atomID )
                {
                    Console::errorfn( LOCALE_STR( "ERROR_SHADER_CYCLIC_SHADER_INCLUDE_LINE" ), frame._name, lineNumber, includeFile );
                    abandon();
                    return;
                }
            }

            if ( !atomLock.owns_lock() )
            {
                atomLock.lock();
            }

            const AtomMap::const_iterator cached = s_atoms.find( atomID );
            frame._includes.insert( atomID );
            if ( cached != s_atoms.cend() )
            {
                frame._includes.insert( std::begin( cached->second._includes ), std::end( cached->second._includes ) );
            }

            if ( frames.size() > s_maxHeaderRecursionLevel ||
                 ( cached != s_atoms.cend() &&
                   frames.size() + cached->second._maxIncludeDepth > s_maxHeaderRecursionLevel ) )
            {
                Console::errorfn( LOCALE_STR( "ERROR_GLSL_INCLUD_LIMIT" ) );
                abandon();
                return;
            }

            if ( cached != s_atoms.cend() )
            {
                const ShaderAtom& atom = cached->second;
                frame._maxIncludeDepth = std::max( frame._maxIncludeDepth, 1u + atom._maxIncludeDepth );
                frame._output.append( atom._source );
                frame._output.append( "\n" );
                if ( frames.size() == 1u )
                {
                    atomLock.unlock();
                }
                continue;
            }

            const ResourcePath& filePath = shaderAtomLocationPrefix[to_U32( typeIndex )];
            DIVIDE_ASSERT( !filePath.empty() );
            string source;
            if ( readFile( filePath, includeFile, FileType::TEXT, source ) != FileError::NONE )
            {
                Console::errorfn( LOCALE_STR( "ERROR_GLSL_NO_INCLUDE_FILE" ), frame._name, lineNumber, includeFile );
                abandon();
                return;
            }
            SetSourceHash( atomID, ShaderCache::HashSourceText( source ) );
            frames.emplace_back( std::make_unique<Frame>( includeFile, source, atomID ) );
        }
    }

    bool ShaderProgram::SaveToCache( const LoadData::ShaderCacheType cache, const LoadData& dataIn, const eastl::vector_set<U64>& atomIDsIn )
    {
        PROFILE_SCOPE( "Shader cache write", Profiler::Category::Streaming );

        bool ret = false;

        UniqueLock<SharedMutex> w_lock( g_cacheLock, std::defer_lock );
        {
            PROFILE_SCOPE( "Shader cache write lock wait", Profiler::Category::Streaming );
            w_lock.lock();
        }
        FileError err = FileError::FILE_EMPTY;
        switch ( cache )
        {
            case LoadData::ShaderCacheType::GLSL:
            {
                if ( !dataIn._sourceCodeGLSL.empty() )
                {
                    {
                        err = writeFile( TxtCacheLocation(),
                                         TxtTargetName( dataIn._shaderName ).string(),
                                         dataIn._sourceCodeGLSL.c_str(),
                                         dataIn._sourceCodeGLSL.length(),
                                         FileType::TEXT );
                    }

                    if ( err != FileError::NONE )
                    {
                        Console::errorfn( LOCALE_STR( "ERROR_SHADER_SAVE_TEXT_FAILED" ), dataIn._shaderName.c_str() );
                    }
                    else
                    {
                        ret = true;
                    }
                }
            } break;
            case LoadData::ShaderCacheType::SPIRV:
            {
                if ( !dataIn._sourceCodeSpirV.empty() )
                {
                    err = writeFile( SpvCacheLocation(),
                                     SpvTargetName( dataIn._shaderName ).string(),
                                     (bufferPtr)dataIn._sourceCodeSpirV.data(),
                                     dataIn._sourceCodeSpirV.size() * sizeof( SpvWord ),
                                     FileType::BINARY );

                    if ( err != FileError::NONE )
                    {
                        Console::errorfn( LOCALE_STR( "ERROR_SHADER_SAVE_SPIRV_FAILED" ), dataIn._shaderName.c_str() );
                    }
                    else
                    {
                        ret = true;
                    }
                }
            } break;
            case LoadData::ShaderCacheType::REFLECTION:
            {
                const ResourcePath location = ReflCacheLocation();
                const ResourcePath target = ReflTargetName( dataIn._shaderName );
                err = Reflection::SaveReflectionData( location, target, dataIn._reflectionData, dataIn._uniforms, atomIDsIn, dataIn._sourceFingerprint );
                if ( err != FileError::NONE )
                {
                    Console::errorfn( LOCALE_STR( "ERROR_SHADER_SAVE_REFL_FAILED" ), dataIn._shaderName.c_str(), Names::fileError[to_base( err )], ( location / target ).string() );
                }
                else
                {
                    ret = true;
                }
            } break;
            default:
            case LoadData::ShaderCacheType::COUNT: break;
        }

        if ( !ret )
        {
            if ( !DeleteCacheLocked( cache, dataIn._shaderName ) )
            {
                NOP();
            }
        }

        return ret;
    }

    bool ShaderProgram::ReadCachedSPIRV( std::istream& stream, std::vector<SpvWord>& spirvOut )
    {
        spirvOut.clear();
        stream.seekg( 0, std::ios::end );
        const std::streamoff byteCount = stream.tellg();
        if ( byteCount <= 0 || byteCount % sizeof( SpvWord ) != 0 )
        {
            return false;
        }

        stream.seekg( 0, std::ios::beg );
        spirvOut.resize( to_size( byteCount ) / sizeof( SpvWord ) );
        if ( !stream.read( reinterpret_cast<char*>( spirvOut.data() ), byteCount ) )
        {
            spirvOut.clear();
            return false;
        }
        return true;
    }

    bool ShaderProgram::LoadFromCache( const LoadData::ShaderCacheType cache, LoadData& dataInOut, eastl::vector_set<U64>& atomIDsOut )
    {
        PROFILE_SCOPE( "Shader cache lookup", Profiler::Category::Streaming );

        if ( !s_useShaderCache )
        {
            return false;
        }

        SharedLock<SharedMutex> r_lock( g_cacheLock, std::defer_lock );
        {
            PROFILE_SCOPE( "Shader cache lookup lock wait", Profiler::Category::Streaming );
            r_lock.lock();
        }

        FileError err = FileError::FILE_EMPTY;
        switch ( cache )
        {
            case LoadData::ShaderCacheType::GLSL:
            {
                err = readFile( TxtCacheLocation(),
                                TxtTargetName( dataInOut._shaderName ).string(),
                                FileType::TEXT,
                                dataInOut._sourceCodeGLSL );
                return err == FileError::NONE;
            }
            case LoadData::ShaderCacheType::SPIRV:
            {
                std::ifstream tempData;
                {
                    err = readFile( SpvCacheLocation(),
                                    SpvTargetName( dataInOut._shaderName ).string(),
                                    FileType::BINARY,
                                    tempData );
                }

                if ( err == FileError::NONE )
                {
                    return ReadCachedSPIRV( tempData, dataInOut._sourceCodeSpirV );
                }

                return false;
            }
            case LoadData::ShaderCacheType::REFLECTION:
            {
                // The reflection file is written last, so it commits the entry and carries the fingerprint of the sources it was built from.
                U64 cachedFingerprint = 0u;
                if ( !Reflection::LoadReflectionData( ReflCacheLocation(), ReflTargetName( dataInOut._shaderName ),
                                                      dataInOut._reflectionData, dataInOut._uniforms, atomIDsOut, cachedFingerprint ) )
                {
                    return false;
                }

                U64 fingerprint = 0u;
                if ( SourceFingerprint( dataInOut._sourceFile.c_str(), atomIDsOut, fingerprint ) && fingerprint == cachedFingerprint )
                {
                    dataInOut._sourceFingerprint = fingerprint;
                    return true;
                }

                r_lock.unlock();
                s_cacheStats._stageStale.fetch_add( 1u, std::memory_order_relaxed );
                if ( !DeleteCache( cache, dataInOut._shaderName ) )
                {
                    NOP();
                }
                return false;
            }
            default:
            case LoadData::ShaderCacheType::COUNT: break;
        }

        return false;
    }

    bool ShaderProgram::loadInternal( hashMap<U64, PerFileShaderData>& fileData, const bool overwrite )
    {
        // The context is thread_local so each call to this should be thread safe.
        // It also keeps the effect files it parsed, so a thread that has not loaded anything since a source changed still holds the old text.
        thread_local U32 t_sourceGeneration = 0u;
        const U32 sourceGeneration = s_sourceGeneration.load( std::memory_order_acquire );
        if ( overwrite || t_sourceGeneration != sourceGeneration )
        {
            glswClearCurrentContext();
            t_sourceGeneration = sourceGeneration;
        }
        glswSetPath(( Paths::Shaders::GLSL::g_GLSLShaderLoc.string() + Paths::g_pathSeparator).c_str(), ".glsl" );

        eastl::vector_set<U64> usedAtomIDs;
        bool loaded = false;
        SCOPE_EXIT
        {
            LockGuard<SharedMutex> lock( s_programLock );
            if ( loaded )
            {
                _usedAtomIDs = MOV( usedAtomIDs );
            }
            else
            {
                // A failed load keeps the atoms it already tracked, so fixing the broken atom still triggers a recompile.
                _usedAtomIDs.insert( usedAtomIDs.begin(), usedAtomIDs.end() );
            }
        };

        std::array<U64, to_base( ShaderType::COUNT )> orderedFiles{};
        size_t orderedFileCount = 0u;
        for ( const ShaderModuleDescriptor& shaderDescriptor : _descriptor._modules )
        {
            const U64 fileHash = _ID( shaderDescriptor._sourceFile.data() );
            if ( fileData.find( fileHash ) == fileData.end() )
            {
                orderedFiles[orderedFileCount++] = fileHash;
            }
            fileData[fileHash]._modules.push_back( shaderDescriptor );
            ShaderModuleDescriptor& newDescriptor = fileData[fileHash]._modules.back();
            newDescriptor._defines.insert( end( newDescriptor._defines ), begin( _descriptor._globalDefines ), end( _descriptor._globalDefines ) );
            usedAtomIDs.insert( _ID( shaderDescriptor._sourceFile.c_str() ) );
        }

        UniformBlockLayouts uniformBlocks{};
        size_t precedingStagesHash = 0u;

        _uniformBlockBuffers.clear();
        _setUsage.fill( false );
        _vertexInputs.fill( false );
        _sampledImages.clear();
        _perDrawDescriptorSetLayout = {};

        for ( size_t fileIndex = 0u; fileIndex < orderedFileCount; ++fileIndex )
        {
            PerFileShaderData& loadDataPerFile = fileData[orderedFiles[fileIndex]];
            for ( const ShaderModuleDescriptor& data : loadDataPerFile._modules )
            {
                const ShaderType type = data._moduleType;
                DIVIDE_ASSERT( type != ShaderType::COUNT );

                ShaderProgram::LoadData& stageData = loadDataPerFile._loadData[to_base( data._moduleType )];
                DIVIDE_ASSERT( stageData._type == ShaderType::COUNT );

                stageData._type = data._moduleType;
                stageData._sourceFile = data._sourceFile.c_str();
                stageData._sourceName = data._sourceFile.substr( 0, data._sourceFile.find_first_of( "." ) ).c_str();
                stageData._sourceName.append( "." );
                stageData._sourceName.append( Names::shaderTypes[to_U8( type )] );
                if ( !data._variant.empty() )
                {
                    stageData._sourceName.append( ("." + data._variant).c_str() );
                }
                stageData._definesHash = DefinesHash( data._defines );
                stageData._shaderName.append(stageData._sourceName );
                if ( stageData._definesHash != 0u )
                {
                    stageData._shaderName.append( ("." + Util::to_string(stageData._definesHash)).c_str());
                }
                if ( precedingStagesHash != 0u )
                {
                    stageData._shaderName.append( Util::StringFormat( ".p{:016x}", precedingStagesHash ).c_str() );
                }

                if ( !loadSourceCode( data._defines, overwrite, stageData, uniformBlocks, usedAtomIDs ) )
                {
                    Console::errorfn(LOCALE_STR("ERROR_SHADER_LOAD_SOURCE_CODE_FAILED"), stageData._shaderName.c_str(), overwrite ? "TRUE" : "FALSE");
                    return false;
                }
                Util::Hash_combine( precedingStagesHash, GetHash( data ) );

                if ( !loadDataPerFile._programName.empty() )
                {
                    loadDataPerFile._programName.append( "-" );
                }
                loadDataPerFile._programName.append( stageData._shaderName.c_str() );
            }

            initUniformUploader( loadDataPerFile );
            initDrawDescriptorSetLayout( loadDataPerFile );
        }

        loaded = true;
        return true;
    }

    bool ResolveSampledImages( const DescriptorSetEntry& entry,
                               const vector<Reflection::ImageEntry>& images,
                               DescriptorSet& scratch,
                               const SampledImageFallback applyFallback )
    {
        bool changed = false;
        const DescriptorSet* current = entry._set;
        for ( const Reflection::ImageEntry& image : images )
        {
            if ( image._bindingSet != to_base(entry._usage) )
            {
                continue;
            }
            U8 bindingIndex = 0u;
            for ( ; bindingIndex < current->_bindingCount; ++bindingIndex )
            {
                if ( current->_bindings[bindingIndex]._slot == image._bindingSlot )
                {
                    break;
                }
            }
            if ( bindingIndex < current->_bindingCount )
            {
                const DescriptorSetBindingData& data = current->_bindings[bindingIndex]._data;
                DIVIDE_GPU_ASSERT( data._type == DescriptorSetBindingType::COMBINED_IMAGE_SAMPLER );
                if ( data._sampledImage._image._srcTexture != nullptr )
                {
                    continue;
                }
            }
            DIVIDE_GPU_ASSERT( !image._isMultiSampled, "Missing active multisampled image binding!" );
            if ( image._isMultiSampled )
            {
                continue;
            }

            if ( !changed )
            {
                scratch = *entry._set;
                current = &scratch;
                changed = true;
            }

            DescriptorSetBinding* binding = nullptr;
            if ( bindingIndex < scratch._bindingCount )
            {
                binding = &scratch._bindings[bindingIndex];
            }
            else
            {
                DIVIDE_GPU_ASSERT( scratch._bindingCount < MAX_BINDINGS_PER_DESCRIPTOR_SET );
                // Reflection gives the slot of any set (entry._usage), so it is added untyped.
                binding = &Detail::AddBindingAtSlot( scratch, image._bindingSlot, image._stageVisibility );
            }
            applyFallback( binding->_data, image );
        }
        return changed;
    }

    bool ShaderProgram::resolveSampledImages( const DescriptorSetEntry& entry, DescriptorSet& resolvedSet ) const
    {
        const auto ApplyFallback = []( DescriptorSetBindingData& data, const Reflection::ImageEntry& image )
        {
            SamplerDescriptor sampler = Texture::DefaultSampler();
            if ( image._isDepth )
            {
                sampler._depthCompareFunc = ComparisonFunction::LEQUAL;
            }
            Set( data, Texture::DefaultTexture( image._textureType, image._sampledDataType, image._isDepth ), sampler );
        };
        return ResolveSampledImages( entry, _sampledImages, resolvedSet, ApplyFallback );
    }

    void ShaderProgram::initDrawDescriptorSetLayout( const PerFileShaderData& loadData )
    {
        const ShaderLoadData& programLoadData = loadData._loadData;

        const auto SetVisibility = []( BindingsPerSet& binding, const Reflection::DataEntry& entry)
        {
            if ( binding._visibility == to_base( ShaderStageVisibility::COUNT ) )
            {
                binding._visibility = to_base( ShaderStageVisibility::NONE );
            }

            binding._visibility |= entry._stageVisibility;
        };

        for ( const LoadData& stageData : programLoadData )
        {
            const Reflection::Data& data = stageData._reflectionData;
            if ( stageData._type == ShaderType::FRAGMENT )
            {
                fragmentOutputs(data._fragmentOutputs);
            }
            else if ( stageData._type == ShaderType::VERTEX )
            {
                vertexInputs( data._vertexInputs );
            }

            for ( const Reflection::ImageEntry& image : data._images )
            {
                _setUsage[image._bindingSet] = true;
                if ( image._combinedImageSampler )
                {
                    const auto existing = std::find_if( _sampledImages.begin(), _sampledImages.end(), [&image]( const Reflection::ImageEntry& it )
                    {
                        return it._bindingSet == image._bindingSet && it._bindingSlot == image._bindingSlot;
                    } );
                    if ( existing == _sampledImages.end() )
                    {
                        _sampledImages.push_back(image);
                    }
                    else
                    {
                        DIVIDE_GPU_ASSERT( existing->_textureType == image._textureType &&
                                           existing->_sampledDataType == image._sampledDataType &&
                                           existing->_isDepth == image._isDepth &&
                                           existing->_isMultiSampled == image._isMultiSampled );
                    }
                }
                if ( image._bindingSet != to_base( DescriptorSetUsage::PER_DRAW ) )
                {
                    continue;
                }

                BindingsPerSet& binding = _perDrawDescriptorSetLayout[image._bindingSlot];
                SetVisibility( binding, image );
                binding._glBinding = GetGLBindingForDescriptorSlot(image._bindingSet, image._bindingSlot);

                if ( image._combinedImageSampler )
                {
                    DIVIDE_GPU_ASSERT( binding._type == DescriptorSetBindingType::COUNT || binding._type == DescriptorSetBindingType::COMBINED_IMAGE_SAMPLER);
                    binding._type = DescriptorSetBindingType::COMBINED_IMAGE_SAMPLER;
                }
                else
                {
                    DIVIDE_GPU_ASSERT( binding._type == DescriptorSetBindingType::COUNT || binding._type == DescriptorSetBindingType::IMAGE );
                    binding._type = DescriptorSetBindingType::IMAGE;
                }
            }

            for ( const Reflection::BufferEntry& buffer : data._buffers )
            {
                _setUsage[buffer._bindingSet] = true;

                if ( buffer._bindingSet != to_base( DescriptorSetUsage::PER_DRAW ) )
                {
                    continue;
                }

                BindingsPerSet& binding = _perDrawDescriptorSetLayout[buffer._bindingSlot];
                SetVisibility( binding, buffer );
                binding._glBinding = GetGLBindingForDescriptorSlot(buffer._bindingSet, buffer._bindingSlot);

                const DescriptorSetBindingType target = buffer._uniformBuffer
                                                                ? (buffer._dynamic ? DescriptorSetBindingType::UNIFORM_BUFFER_DYNAMIC : DescriptorSetBindingType::UNIFORM_BUFFER_STATIC)
                                                                : (buffer._dynamic ? DescriptorSetBindingType::SHADER_STORAGE_BUFFER_DYNAMIC : DescriptorSetBindingType::SHADER_STORAGE_BUFFER_STATIC);
                DIVIDE_GPU_ASSERT( binding._type == DescriptorSetBindingType::COUNT || binding._type == target);
                binding._type = target;
            }
        }
    }

    void ShaderProgram::initUniformUploader( const PerFileShaderData& loadData )
    {
        const ShaderLoadData& programLoadData = loadData._loadData;

        for ( const LoadData& stageData : programLoadData )
        {
            if ( stageData._type == ShaderType::COUNT )
            {
                continue;
            }

            const Reflection::BufferEntry* uniformBlock = Reflection::FindUniformBlock( stageData._reflectionData );

            if ( uniformBlock != nullptr )
            {
                bool found = false;
                for ( UniformBlockUploader& block : _uniformBlockBuffers )
                {
                    const Reflection::BufferEntry& uploaderBlock = block.uniformBlock();
                    if ( uploaderBlock._bindingSet != stageData._reflectionData._uniformBlockBindingSet ||
                         uploaderBlock._bindingSlot != stageData._reflectionData._uniformBlockBindingIndex )
                    {
                        continue;
                    }

                    block.toggleStageVisibility( uniformBlock->_stageVisibility, true );
                    found = true;
                    break;
                }

                if ( !found )
                {
                    _uniformBlockBuffers.emplace_back( _context, loadData._programName.c_str(), *uniformBlock, uniformBlock->_stageVisibility );
                }
            }
        }
    }

    void ShaderProgram::uploadUniformData( const UniformData& data ) noexcept
    {
        PROFILE_SCOPE_AUTO( Profiler::Category::Graphics );

        for ( auto& blockBuffer : _uniformBlockBuffers )
        {
            blockBuffer.uploadUniformData( data );
        }
    }

    UniformCommitResult ShaderProgram::commitUniformData( DescriptorSet& set )
    {
        UniformCommitResult ret = UniformCommitResult::UNCHANGED;
        for ( auto& blockBuffer : _uniformBlockBuffers )
        {
            ret = CombineUniformCommitResults( ret, blockBuffer.commit( set ) );
        }

        return ret;
    }

    Reflection::PushConstantsState ShaderProgram::DetectPushConstantsUsage( const string& source, const RenderAPI renderAPI ) noexcept
    {
        PROFILE_SCOPE( "Shader push-constant detection", Profiler::Category::Streaming );

        bool use0 = false;
        bool use1 = false;

        string line;
        istringstream input(source);
        while (Util::GetLine(input, line))
        {
            // ignore engine defines (all other comments should be stripped at this point)
            if (line.starts_with("/*Engine define:") || line.find("PushData") == string::npos)
            {
                continue;
            }
            // ignore uniform declarations
            if (renderAPI == RenderAPI::OpenGL)
            {
                if (ctre::match<R"(^\s*layout\s*\([^)]*\)\s*uniform\s+\w+\s+PushData[01]\s*;\s*$)">(line))
                {
                    continue;
                }
            }
            else //(Vulkan)
            {
                if (ctre::match<R"(^\s*\w+\s+PushData[01]\s*;\s*$)">(line))
                {
                    continue;
                }
            }

            use0 = use0 || ctre::search<R"((^|[^A-Za-z0-9_])PushData0([^A-Za-z0-9_]|$))">(line);
            use1 = use1 || ctre::search<R"((^|[^A-Za-z0-9_])PushData1([^A-Za-z0-9_]|$))">(line);

            if (use0 && use1)
            {
                return Reflection::PushConstantsState::USED_BOTH;
            }
        }

        if (use0)
            return Reflection::PushConstantsState::USED_SLOT_1;
        if (use1)
            return Reflection::PushConstantsState::USED_SLOT_2;
        return Reflection::PushConstantsState::NOT_USED;
    }

    U8 ShaderProgram::FindUniformBlockIndex( const UniformBlockLayouts& uniformBlocks,
                                            const Reflection::UniformsSet& uniforms ) noexcept
    {
        static_assert( std::tuple_size_v<UniformBlockLayouts> == s_uniformSlots.size() );
        if ( uniforms.empty() )
        {
            return Reflection::INVALID_BINDING_INDEX;
        }

        for ( U8 i = 0u; i < uniformBlocks.size(); ++i )
        {
            if ( uniformBlocks[i] == uniforms )
            {
                return i;
            }
        }
        for ( U8 i = 0u; i < uniformBlocks.size(); ++i )
        {
            if ( uniformBlocks[i].empty() )
            {
                return i;
            }
        }
        return Reflection::INVALID_BINDING_INDEX;
    }

    bool ShaderProgram::CachedUniformBlockMatches( const UniformBlockLayouts& uniformBlocks,
                                                   const LoadData& data, U8& blockIndexOut ) noexcept
    {
        blockIndexOut = FindUniformBlockIndex( uniformBlocks, data._uniforms );
        const U8 cachedBinding = data._reflectionData._uniformBlockBindingIndex;
        return data._uniforms.empty()
            ? cachedBinding == Reflection::INVALID_BINDING_INDEX
            : blockIndexOut != Reflection::INVALID_BINDING_INDEX &&
              cachedBinding == to_base( s_uniformSlots[blockIndexOut] );
    }

    bool ShaderProgram::loadSourceCode( const ModuleDefines& defines, const bool reloadExisting,
                                        LoadData& loadDataInOut, UniformBlockLayouts& uniformBlocksInOut,
                                        eastl::vector_set<U64>& usedAtomIDsInOut )
    {
        PROFILE_SCOPE( "Shader source loading", Profiler::Category::Streaming );

        loadDataInOut._sourceCodeGLSL.clear();
        loadDataInOut._sourceCodeSpirV.clear();
        loadDataInOut._uniforms.clear();
        loadDataInOut._reflectionData = {};

        loadDataInOut._sourceFingerprint = 0u;

        const bool cacheEnabled = s_useShaderCache && useShaderCache();
        const D64 startUS = Time::App::ElapsedMicroseconds();

        eastl::vector_set<U64> atomIDs;
        if ( reloadExisting )
        {
            DIVIDE_EXPECTED_CALL( DeleteCache( LoadData::ShaderCacheType::COUNT, loadDataInOut._shaderName ) );
            if ( s_useShaderCache )
            {
                RefreshSourceHash( Paths::Shaders::GLSL::g_GLSLShaderLoc, loadDataInOut._sourceFile.c_str() );
            }
        }
        else if ( cacheEnabled && LoadFromCache( LoadData::ShaderCacheType::REFLECTION, loadDataInOut, atomIDs ) )
        {
            U8 blockIndex = Reflection::INVALID_BINDING_INDEX;
            if ( CachedUniformBlockMatches( uniformBlocksInOut, loadDataInOut, blockIndex ) &&
                 ( !s_loadCachedSpirV ||
                   ( LoadFromCache( LoadData::ShaderCacheType::SPIRV, loadDataInOut, atomIDs ) &&
                     !loadDataInOut._sourceCodeSpirV.empty() ) ) &&
                 ( s_renderAPI != RenderAPI::OpenGL ||
                   LoadFromCache( LoadData::ShaderCacheType::GLSL, loadDataInOut, atomIDs ) ) )
            {
                if ( blockIndex != Reflection::INVALID_BINDING_INDEX )
                {
                    uniformBlocksInOut[blockIndex] = loadDataInOut._uniforms;
                }
                usedAtomIDsInOut.insert( begin( atomIDs ), end( atomIDs ) );
                s_cacheStats._stageHits.fetch_add( 1u, std::memory_order_relaxed );
                s_cacheStats._stageHitUS.fetch_add( ElapsedUS( startUS ), std::memory_order_relaxed );
                return true;
            }
        }

        // A cache entry is usable only as a complete, layout-compatible set.
        loadDataInOut._sourceCodeGLSL.clear();
        loadDataInOut._sourceCodeSpirV.clear();
        loadDataInOut._uniforms.clear();
        loadDataInOut._reflectionData = {};
        loadDataInOut._sourceFingerprint = 0u;
        atomIDs.clear();
        loadAndParseGLSL( resourceName(), s_renderAPI, defines, loadDataInOut, uniformBlocksInOut, atomIDs );
        usedAtomIDsInOut.insert( begin( atomIDs ), end( atomIDs ) );
        if ( loadDataInOut._sourceCodeGLSL.empty() )
        {
            return false;
        }
        if ( s_useShaderCache && !SourceFingerprint( loadDataInOut._sourceFile.c_str(), atomIDs, loadDataInOut._sourceFingerprint ) )
        {
            Console::errorfn( LOCALE_STR( "ERROR_SHADER_CACHE_NO_SOURCE_HASH_SHADER" ), loadDataInOut._shaderName.c_str() );
        }
        SaveToCache( LoadData::ShaderCacheType::GLSL, loadDataInOut, atomIDs );

        if ( !SpirvHelper::GLSLtoSPV( loadDataInOut._type, loadDataInOut._sourceCodeGLSL.c_str(), loadDataInOut._sourceCodeSpirV, s_renderAPI ) )
        {
            Console::errorfn( LOCALE_STR( "ERROR_SHADER_CONVERSION_SPIRV_FAILED" ), loadDataInOut._shaderName.c_str() );
            if ( !DeleteCache( LoadData::ShaderCacheType::GLSL, loadDataInOut._shaderName ) )
            {
                NOP();
            }
            return false;
        }
        SaveToCache( LoadData::ShaderCacheType::SPIRV, loadDataInOut, atomIDs );

        if ( !SpirvHelper::BuildReflectionData( loadDataInOut._type, loadDataInOut._sourceCodeSpirV, s_renderAPI, loadDataInOut._reflectionData ) )
        {
            Console::errorfn( LOCALE_STR( "ERROR_SHADER_REFLECTION_SPIRV_FAILED" ), loadDataInOut._shaderName.c_str() );
            return false;
        }
        loadDataInOut._reflectionData._pushConstantsState = DetectPushConstantsUsage( loadDataInOut._sourceCodeGLSL, s_renderAPI );
        SaveToCache( LoadData::ShaderCacheType::REFLECTION, loadDataInOut, atomIDs );

        s_cacheStats._stageMisses.fetch_add( 1u, std::memory_order_relaxed );
        s_cacheStats._stageMissUS.fetch_add( ElapsedUS( startUS ), std::memory_order_relaxed );
        return true;
    }

    void ShaderProgram::loadAndParseGLSL( const std::string_view programName,
                                          const RenderAPI renderAPI,
                                          const ModuleDefines& defines,
                                          LoadData& loadDataInOut,
                                          UniformBlockLayouts& uniformBlocksInOut,
                                          eastl::vector_set<U64>& atomIDsInOut )
    {
        PROFILE_SCOPE( "Shader GLSL loading and parsing", Profiler::Category::Streaming );

        auto& glslCodeOut = loadDataInOut._sourceCodeGLSL;
        glslCodeOut.resize( 0 );

        // Use GLSW to read the appropriate part of the effect file
        // based on the specified stage and properties
        const char* sourceCodeStr = glswGetShader( loadDataInOut._sourceName.c_str() );
        if ( sourceCodeStr != nullptr )
        {
            glslCodeOut.append( sourceCodeStr );
        }

        // GLSW may fail for various reasons (not a valid effect stage, invalid name, etc).
        if ( glslCodeOut.empty() )
        {
            return;
        }

        string headerDescription;
        {

            string header;
            for ( const auto& [defineString, appendPrefix] : defines )
            {
                // Placeholders are ignored
                if ( defineString == "DEFINE_PLACEHOLDER" )
                {
                    continue;
                }

                // We manually add define dressing if needed
                header.append( (appendPrefix ? "#define " : "") + defineString + '\n' );
            }

            for ( const auto& [defineString, appendPrefix] : defines )
            {
                // Placeholders are ignored
                if ( !appendPrefix || defineString == "DEFINE_PLACEHOLDER" )
                {
                    continue;
                }

                // We also add a comment so that we can check what defines we have set because
                // the shader preprocessor strips defines before sending the code to the GPU
                headerDescription.append( "/*Engine define: [ " + defineString + " ]*/\n" );
            }
            // And replace in place with our program's headers created earlier
            Util::ReplaceStringInPlace( glslCodeOut, "___CUSTOM_DEFINES___", header );
            
            PreprocessIncludes( programName, glslCodeOut, atomIDsInOut );

            if (!Preprocessor::PreProcessMacros( loadDataInOut._shaderName, glslCodeOut ))
            {
                glslCodeOut.clear();
                return;
            }

            Reflection::PreProcessUniforms( glslCodeOut, loadDataInOut._uniforms );
        }

        if ( !loadDataInOut._uniforms.empty() )
        {
            const U8 blockIndex = FindUniformBlockIndex( uniformBlocksInOut, loadDataInOut._uniforms );
            if ( blockIndex == Reflection::INVALID_BINDING_INDEX )
            {
                Console::errorfn( LOCALE_STR( "ERROR_SHADER_PROGRAM_REQUIRES_MORE_THAN_TWO" ), programName );
                glslCodeOut.clear();
                return;
            }

            loadDataInOut._reflectionData._uniformBlockBindingSet = to_base( DescriptorSetUsage::PER_DRAW );
            loadDataInOut._reflectionData._uniformBlockBindingIndex = to_base( s_uniformSlots[blockIndex] );

            string& uniformBlock = loadDataInOut._uniformBlock;
            uniformBlock = "layout( ";
            if ( renderAPI == RenderAPI::Vulkan )
            {
                uniformBlock.append( Util::StringFormat( "set = {}, ", to_base( DescriptorSetUsage::PER_DRAW ) ) );
            }
            uniformBlock.append( "binding = {}, std140 ) uniform {} {{" );

            for ( const Reflection::UniformDeclaration& uniform : loadDataInOut._uniforms )
            {
                uniformBlock.append( Util::StringFormat( "\n    {} {};", uniform._type.c_str(), uniform._name.c_str() ) );
            }
            uniformBlock.append( "\n}} ");
            uniformBlock.append(Util::StringFormat("{};", UNIFORM_BLOCK_NAME));

            for ( const Reflection::UniformDeclaration& uniform : loadDataInOut._uniforms )
            {
                const string rawName = uniform._name.substr( 0, uniform._name.find_first_of( "[" ) ).c_str();
                uniformBlock.append( Util::StringFormat( "\n#define {} {}.{}", rawName.c_str(), UNIFORM_BLOCK_NAME, rawName.c_str() ) );
            }

            const U8 layoutIndex = renderAPI == RenderAPI::Vulkan
                ? loadDataInOut._reflectionData._uniformBlockBindingIndex
                : ShaderProgram::GetGLBindingForDescriptorSlot( DescriptorSetUsage::PER_DRAW,
                                                                loadDataInOut._reflectionData._uniformBlockBindingIndex );

            Util::StringFormatTo( uniformBlock, uniformBlock.c_str(), layoutIndex, Util::StringFormat( "dvd_UniformBlock_{}", blockIndex ) );

            uniformBlocksInOut[blockIndex] = loadDataInOut._uniforms;
        }

        string pushConstantCodeBlock{};
        if ( renderAPI == RenderAPI::Vulkan )
        {
            pushConstantCodeBlock =
                "layout( push_constant ) uniform constants\n"
                "{\n"
                "   mat4 PushData0;\n"
                "   mat4 PushData1;\n"
                "};";
        }
        else
        {
            pushConstantCodeBlock = Util::StringFormat(
                "layout(location = {}) uniform mat4 PushData0;\n"
                "layout(location = {}) uniform mat4 PushData1;",
                GL_PUSH_CONSTANTS_LOCATION, GL_PUSH_CONSTANTS_LOCATION + 1);
        }

        Util::ReplaceStringInPlace( loadDataInOut._sourceCodeGLSL, "___PROGRAM_NAME___", Util::StringFormat("/*[ {} ]*/", loadDataInOut._shaderName.c_str()));
        Util::ReplaceStringInPlace( loadDataInOut._sourceCodeGLSL, "___CUSTOM_UNIFORMS___", loadDataInOut._uniformBlock );
        Util::ReplaceStringInPlace( loadDataInOut._sourceCodeGLSL, "___PUSH_CONSTANTS_DEFINE___", pushConstantCodeBlock );
        Util::ReplaceStringInPlace( loadDataInOut._sourceCodeGLSL, "___ENGINE_DEFINE_LIST___", headerDescription);
    }

    void ShaderProgram::EraseAtom( const U64 atomHash )
    {
        LockGuard<Mutex> w_lock( s_atomLock );
        EraseAtomLocked(atomHash);
    }

    void ShaderProgram::EraseAtomLocked( const U64 atomHash )
    {
        for ( auto it = s_atoms.begin(); it != s_atoms.end(); )
        {
            if ( it->first == atomHash || it->second._includes.contains( atomHash ) )
            {
                it = s_atoms.erase( it );
            }
            else
            {
                ++it;
            }
        }
    }

    void ShaderProgram::OnAtomChange( const std::string_view dir, const std::string_view atomName, const FileUpdateEvent evt )
    {
        DIVIDE_GPU_ASSERT( evt != FileUpdateEvent::COUNT );

        // Do nothing if the specified file is "deleted". We do not want to break running programs
        // ADD and MODIFY events should get processed as usual
        if ( evt == FileUpdateEvent::DELETED )
        {
            return;
        }

        const U64 atomNameHash = _ID( string{ atomName }.c_str() );
        EraseAtom(atomNameHash);

        if ( s_useShaderCache )
        {
            // A file that can no longer be read loses its hash, so the stages built from it are not cached until it returns
            RefreshSourceHash( ResourcePath{ dir }, atomName );
        }
        s_sourceGeneration.fetch_add( 1u, std::memory_order_release );

        //Get list of shader programs that use the atom and rebuild all shaders in list;
        SharedLock<SharedMutex> lock( s_programLock );
        for ( ShaderProgram* program : s_shaderPrograms )
        {
            if ( program == nullptr )
            {
                continue;
            }

            for ( const U64 atomID : program->_usedAtomIDs )
            {
                if ( atomID == atomNameHash )
                {
                    QueueRecompile( program );
                    break;
                }
            }
        }
    }

};
