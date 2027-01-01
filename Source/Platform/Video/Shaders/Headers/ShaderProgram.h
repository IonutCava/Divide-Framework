/*
   Copyright (c) 2018-2026 DIVIDE-Studio
   Copyright (c) 2009-2026 Ionut Cava

   This file is part of DIVIDE Framework.

   Permission is hereby granted, free of charge, to any person obtaining a copy
   of this software
   and associated documentation files (the "Software"), to deal in the Software
   without restriction,
   including without limitation the rights to use, copy, modify, merge, publish,
   distribute, sublicense,
   and/or sell copies of the Software, and to permit persons to whom the
   Software is furnished to do so,
   subject to the following conditions:

   The above copyright notice and this permission notice shall be included in
   all copies or substantial portions of the Software.

   THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
   IMPLIED,
   INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY, FITNESS FOR A
   PARTICULAR PURPOSE AND NONINFRINGEMENT.
   IN NO EVENT SHALL THE AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM,
   DAMAGES OR OTHER LIABILITY,
   WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM, OUT OF OR
   IN CONNECTION WITH THE SOFTWARE
   OR THE USE OR OTHER DEALINGS IN THE SOFTWARE.

 */

#pragma once
#ifndef DVD_SHADER_PROGRAM_H_
#define DVD_SHADER_PROGRAM_H_

#include "ShaderProgramFwd.h"
#include "ShaderDataUploader.h"

#include "Core/Resources/Headers/Resource.h"
#include "Platform/Video/Headers/GraphicsResource.h"
#include "Platform/Video/Headers/AttributeDescriptor.h"

namespace FW
{
    class FileWatcher;
};

namespace Divide
{

    class Kernel;
    class Camera;
    class Material;
    class ResourceCache;
    class PlatformContext;

    struct Configuration;

    enum class FileUpdateEvent : U8;

    using SpvWord = U32;

    class ShaderProgram;

    namespace ShaderCache
    {
        /// "Stage" counts cached shader stages (reflection + SPIR-V + GLSL). "Binary" counts the backend's
        /// driver-compiled objects: OpenGL program binaries and Vulkan pipelines served by the pipeline cache.
        struct Stats
        {
            std::atomic<U64> _stageHitUS{ 0u };
            std::atomic<U64> _stageMissUS{ 0u };
            std::atomic<U64> _binaryHitUS{ 0u };
            std::atomic<U64> _binaryMissUS{ 0u };
            std::atomic<U32> _stageHits{ 0u };
            std::atomic<U32> _stageMisses{ 0u };
            std::atomic<U32> _stageStale{ 0u };
            std::atomic<U32> _binaryHits{ 0u };
            std::atomic<U32> _binaryMisses{ 0u };
            std::atomic<U32> _binaryRejected{ 0u };
            std::atomic<U32> _binarySaves{ 0u };
            std::atomic<U32> _variantsPruned{ 0u };
        };

        /// One shader cache variant folder in a backend directory
        struct Variant
        {
            string _name;
            I64 _lastUsed{ 0 }; ///< Larger is more recent
        };

        [[nodiscard]] ResourcePath BackendDirectory( RenderAPI api );
        /// Where the active backend keeps its driver-compiled binaries for the current generated header
        [[nodiscard]] ResourcePath BinaryDirectory();
        [[nodiscard]] Stats& GetStats() noexcept;
        void LogStats();

        /// Line endings do not contribute, so a CRLF and an LF checkout of the same file hash the same
        [[nodiscard]] constexpr U64 HashSourceText( const std::string_view text ) noexcept
        {
            U64 hash = val_64_const;
            for ( const char character : text )
            {
                if ( character != '\r' )
                {
                    hash = ( hash ^ std::bit_cast<U8>( character ) ) * prime_64_const;
                }
            }
            return hash;
        }

        [[nodiscard]] constexpr U64 CombineFingerprint( const U64 seed, const U64 value ) noexcept
        {
            return seed ^ ( value + 0x9E3779B97F4A7C15ull + ( seed << 6u ) + ( seed >> 2u ) );
        }

        /// Prefix of every cached driver binary. The payload that follows it is opaque driver data.
        struct BinaryHeader
        {
            static constexpr U32 MAGIC = 0x42445644u;
            static constexpr U32 VERSION = 1u;

            U64 _driverHash{ 0u };  ///< Device and driver that produced the payload
            U64 _contentKey{ 0u };  ///< Shader sources and options the payload was built from
            U64 _payloadHash{ 0u };
            U32 _magic{ MAGIC };
            U32 _version{ VERSION };
            U32 _format{ 0u };      ///< Backend-defined payload format
            U32 _payloadSize{ 0u };
        };

        [[nodiscard]] U64 HashBytes( std::span<const Byte> bytes ) noexcept;
        [[nodiscard]] BinaryHeader MakeBinaryHeader( U64 driverHash, U64 contentKey, U32 format, std::span<const Byte> payload ) noexcept;
        /// Returns the payload when the file is intact and was written for this driver and content; an empty span otherwise
        [[nodiscard]] std::span<const Byte> ValidateBinary( std::span<const Byte> file, U64 driverHash, U64 contentKey, U32& formatOut ) noexcept;
        [[nodiscard]] bool ReadBinary( const ResourcePath& directory, std::string_view fileName, vector<Byte>& fileOut );
        /// Writes to a temporary sibling and renames it over the target, so a reader never sees a partial file
        [[nodiscard]] bool WriteBinary( const ResourcePath& directory, std::string_view fileName, const BinaryHeader& header, std::span<const Byte> payload );
        /// Hashes and writes the payload on the low priority task pool, which must still be accepting work
        void WriteBinaryAsync( PlatformContext& context, const ResourcePath& directory, std::string_view fileName, U64 driverHash, U64 contentKey, U32 format, vector<Byte>&& payload );

        /// Names every variant except `current`, the keepCount - 1 most recently used others, and any used at or after `protectedSince`
        [[nodiscard]] vector<string> SelectStaleVariants( std::span<const Variant> variants, std::string_view current, size_t keepCount, I64 protectedSince );
        /// Marks `current` as used now and deletes the stale folders in `parent`; files are left alone. Returns how many were deleted.
        U32 PruneVariants( const ResourcePath& parent, std::string_view current, size_t keepCount, std::chrono::hours gracePeriod );
        /// Prunes the active backend's cache variants on the low priority task pool, which must be accepting work
        void PruneStaleVariantsAsync( PlatformContext& context );
    }

    namespace Attorney
    {
        class ShaderProgramTestAccess;
    }

    namespace TypeUtil
    {
        [[nodiscard]] const char* DescriptorSetUsageToString( DescriptorSetUsage setUsage ) noexcept;
        [[nodiscard]] DescriptorSetUsage StringToDescriptorSetUsage( const string& name );
    };

    FWD_DECLARE_MANAGED_CLASS( ShaderModule );

    class ShaderModule : public GUIDWrapper, public GraphicsResource
    {
    protected:
        using ShaderMap = hashMap<U64, ShaderModule_uptr>;

        // 10 seconds should be enough
        static constexpr U32 MAX_FRAME_LIFETIME = Config::TARGET_FRAME_RATE * 10;

    public:
        explicit ShaderModule( GFXDevice& context, const std::string_view name );
        virtual ~ShaderModule() override;

        void registerParent(ShaderProgram* parent);
        void deregisterParent(ShaderProgram* parent);

        PROPERTY_R( Str<256>, name );
        PROPERTY_R( bool, valid, false );
        PROPERTY_R( bool, inUse, true );
        PROPERTY_R( U32, generation, 0u);
        PROPERTY_R( U64, lastUsedFrame, U64_MAX - MAX_FRAME_LIFETIME - 1u);

    
    public:
        // ======================= static data ========================= //
        /// Returns a reference to an already loaded shader, null otherwise
        static ShaderModule* GetShader( const std::string_view name );

        static void Idle(bool fast);
        static void InitStaticData();
        static void DestroyStaticData();

    protected:
        static ShaderModule* GetShaderLocked( const std::string_view name );

        /// Call with s_shaderNameLock held. A module this replaces lives on until the last program using it lets go.
        static ShaderModule* StoreLocked( U64 nameHash, ShaderModule_uptr&& module );

    protected:
        Mutex _parentLock;
        fixed_vector<ShaderProgram*, 4, true> _parents;

    protected:
        /// Shader cache
        static std::atomic_bool s_modulesRemoved;
        static ShaderMap s_shaderNameMap;
        static vector<ShaderModule_uptr> s_retiredModules;
        static SharedMutex s_shaderNameLock;
    };

    NOINITVTABLE_CLASS(ShaderProgram) : public CachedResource,
                                        public GraphicsResource
    {
    public:
        static constexpr const char* UNIFORM_BLOCK_NAME = "dvd_uniforms";
        static constexpr I32 GL_PUSH_CONSTANTS_LOCATION = 18;

        // one per shader type!
        struct LoadData
        {
            enum class SourceCodeSource : U8
            {
                SOURCE_FILES,
                TEXT_CACHE,
                SPIRV_CACHE,
                COUNT
            };
            enum class ShaderCacheType : U8
            {
                GLSL,
                SPIRV,
                REFLECTION,
                COUNT
            };

            Reflection::UniformsSet _uniforms;
            std::vector<SpvWord> _sourceCodeSpirV;
            string _sourceCodeGLSL;
            Str<256> _sourceName{};
            Str<256> _shaderName{};
            Str<256> _sourceFile{};
            /// Identifies the source file and every included atom this stage was built from. Zero: not cacheable.
            U64 _sourceFingerprint{ 0u };
            size_t _definesHash{ 0u };
            ShaderType _type{ ShaderType::COUNT };
            string _uniformBlock{};
            Reflection::Data _reflectionData{};
            bool _compiled{ false };
        };

        struct ShaderQueueEntry
        {
            ShaderProgram* _program{nullptr};
            U32 _queueDelay{0u};
            U32 _queueDelayHighWaterMark{1u};
        };

        using RenderTargets = std::array<bool, to_base( RTColourAttachmentSlot::COUNT )>;
        using ShaderLoadData = std::array<LoadData, to_base( ShaderType::COUNT )>;
        using UniformBlockLayouts = std::array<Reflection::UniformsSet, 2u>;

        using ShaderProgramMap = fixed_vector<ShaderProgram*, U16_MAX, true>;

        struct ShaderAtom
        {
            string _source;
            eastl::vector_set<U64> _includes;
            size_t _maxIncludeDepth{ 0u };
        };
        using AtomMap = hashMap<U64 /*name hash*/, ShaderAtom>;
        using ShaderQueue = eastl::stack<ShaderQueueEntry, vector<ShaderQueueEntry>>;

        struct BindingsPerSet
        {
            BaseType<ShaderStageVisibility> _visibility{ to_base( ShaderStageVisibility::NONE ) };
            DescriptorSetBindingType _type{ DescriptorSetBindingType::COUNT };
            U8 _glBinding{ INVALID_TEXTURE_BINDING };
        };
        using BindingsPerSetArray = std::array<BindingsPerSet, MAX_BINDINGS_PER_DESCRIPTOR_SET>;
        using SetUsageData = std::array<bool, to_base(DescriptorSetUsage::COUNT)>;
        using BindingSetData = std::array<BindingsPerSetArray, to_base( DescriptorSetUsage::COUNT )>;

    public:
        explicit ShaderProgram( PlatformContext& context, const ResourceDescriptor<ShaderProgram>& descriptor );

        ~ShaderProgram() override;

        bool load( PlatformContext& context ) override;
        bool postLoad() override;
        bool unload() override;

        inline bool recompile()
        {
            bool skipped = false;
            return recompile( skipped );
        }

        bool recompile( bool& skipped );

        [[nodiscard]] virtual ShaderResult requestPrelink( Handle<ShaderProgram> ) ///< Any thread. PENDING until the program can draw
        {
            return ShaderResult::OK;
        }

        virtual ShaderResult validatePreBind( const Configuration& config, bool rebind = true );

        void uploadUniformData( const UniformData& data ) noexcept;
        [[nodiscard]] UniformCommitResult commitUniformData( DescriptorSet& set );
        // On false, the caller must use entry._set rather than resolvedSet.
        [[nodiscard]] bool resolveSampledImages( const DescriptorSetEntry& entry, DescriptorSet& resolvedSet ) const;

        //==================== static methods ===============================//
        static void Idle( PlatformContext& platformContext, bool fast );
        static void InitStaticData();
        static void DestroyStaticData();

        [[nodiscard]] static ErrorCode OnStartup( PlatformContext& context);
        [[nodiscard]] static bool OnShutdown();

        /// Queue a shaderProgram recompile request
        static bool RecompileShaderProgram( const std::string_view name );
        /// Remove a shaderProgram from the program cache
        static bool UnregisterShaderProgram( ShaderProgram* shaderProgram );
        /// Add a shaderProgram to the program cache
        static void RegisterShaderProgram( ShaderProgram* shaderProgram );

        static void RebuildAllShaders();

        [[nodiscard]] static vector<ResourcePath> GetAllAtomLocations();

        /// Identifies exactly what a backend hands to the driver for the stages of one module: their GLSL, or their SPIR-V when spirvInput is set.
        /// Zero when any stage is not cacheable.
        [[nodiscard]] static U64 DriverInputKey( const ShaderLoadData& stages, bool spirvInput ) noexcept;

        [[nodiscard]] static I32 ShaderProgramCount() noexcept
        {
            return s_shaderCount.load( std::memory_order_relaxed );
        }

        [[nodiscard]] inline const ShaderProgramDescriptor& descriptor() const noexcept
        {
            return _descriptor;
        }

        static void OnAtomChange( std::string_view dir, std::string_view atomName, FileUpdateEvent evt );

        [[nodiscard]] static U8 GetGLBindingForDescriptorSlot( U8 usageIndex, U8 slot ) noexcept;
        [[nodiscard]] static U8 GetGLBindingForDescriptorSlot( DescriptorSetUsage usage, U8 slot ) noexcept;
        [[nodiscard]] static std::pair<DescriptorSetUsage, U8> GetDescriptorSlotForGLBinding( U8 binding, DescriptorSetBindingType type ) noexcept;

        [[nodiscard]] static BindingSetData& GetBindingSetData() noexcept;

        template<DescriptorSlot Slot>
        static void RegisterSetLayoutBinding( const Slot slot, const DescriptorSetBindingType type, const ShaderStageVisibility visibility )
        {
            RegisterSetLayoutBinding( UsageOf( slot ), to_base( slot ), type, visibility );
        }
        static ErrorCode SubmitSetLayouts(GFXDevice& gfx);
        static U32  GetBindingCount( DescriptorSetUsage usage, DescriptorSetBindingType type);

        PROPERTY_RW( bool, highPriority, true );
        PROPERTY_RW( bool, useShaderCache, true );
        PROPERTY_R_IW( BindingsPerSetArray, perDrawDescriptorSetLayout );
        PROPERTY_R_IW( RenderTargets, fragmentOutputs );
        PROPERTY_R_IW( AttributeFlags, vertexInputs );
        PROPERTY_R_IW( SetUsageData, setUsage );

        static SharedMutex g_cacheLock;

    protected:

        vector<Reflection::ImageEntry> _sampledImages;
        static bool SaveToCache( LoadData::ShaderCacheType cache, const LoadData& dataIn, const eastl::vector_set<U64>& atomIDsIn );
        static bool LoadFromCache( LoadData::ShaderCacheType cache, LoadData& dataInOut, eastl::vector_set<U64>& atomIDsOut );
        static bool ReadCachedSPIRV( std::istream& stream, std::vector<SpvWord>& spirvOut );

        /// Records the content hash of a shader source or atom file. Returns false if the file cannot be read.
        static bool RefreshSourceHash( const ResourcePath& directory, std::string_view fileName );
        static void SetSourceHash( U64 nameHash, U64 contentHash );
        static void ClearSourceHashes();
        /// Fails if the source file or any atom has no recorded content hash
        [[nodiscard]] static bool SourceFingerprint( std::string_view sourceFile, const eastl::vector_set<U64>& atomIDs, U64& fingerprintOut );

    protected:
        /// Queues the program once. A pending retry is dropped, so a new request recompiles it without the retry delay.
        static void QueueRecompile( ShaderProgram* program );
        /// Drops the program's queued recompile and pending retry.
        static void DropQueuedRecompiles( const ShaderProgram* program );
        /// A counted handle that keeps the program loaded, or INVALID_HANDLE if it is no longer registered
        [[nodiscard]] static Handle<ShaderProgram> RetainRegisteredProgram( const ShaderProgram* program );
        static void EraseQueued( ShaderQueue& queue, const ShaderProgram* program );
        static void UpdateQueuedRecompileCount();

        static ShaderQueue s_recompileQueue;
        static ShaderQueue s_recompileFailedQueue;
        /// Guards both recompile queues. Never held while a program recompiles.
        /// Code that also needs s_programLock takes it first.
        static Mutex s_recompileQueueLock;
        static std::atomic_size_t s_queuedRecompileCount;
        /// Shader program cache
        static ShaderProgramMap s_shaderPrograms;

        struct LastRequestedShader
        {
            ShaderProgram* _program{ nullptr };
            Handle<ShaderProgram> _handle{ INVALID_HANDLE<ShaderProgram> };
        };
        static LastRequestedShader s_lastRequestedShaderProgram;
        static SharedMutex s_programLock;

    protected:
        virtual bool loadInternal( hashMap<U64, PerFileShaderData>& fileData, bool overwrite );

        bool loadSourceCode( const ModuleDefines& defines,
                             bool reloadExisting,
                             LoadData& loadDataInOut,
                             UniformBlockLayouts& uniformBlocksInOut,
                             eastl::vector_set<U64>& usedAtomIDsInOut );

        static U8 FindUniformBlockIndex( const UniformBlockLayouts& uniformBlocks,
                                         const Reflection::UniformsSet& uniforms ) noexcept;
        static bool CachedUniformBlockMatches( const UniformBlockLayouts& uniformBlocks,
                                               const LoadData& data, U8& blockIndexOut ) noexcept;

        static void loadAndParseGLSL( std::string_view programName,
                                      RenderAPI renderAPI,
                                      const ModuleDefines& defines,
                                      LoadData& loadDataInOut,
                                      UniformBlockLayouts& uniformBlocksInOut,
                                      eastl::vector_set<U64>& atomIDsInOut );

        void initDrawDescriptorSetLayout( const PerFileShaderData& loadData );
        void initUniformUploader( const PerFileShaderData& loadData );


    private:
        friend class Attorney::ShaderProgramTestAccess;

        struct BindingSlotCounters
        {
            U8 _texture{ 0u };
            U8 _image{ 0u };
            U8 _uniformBuffer{ 0u };
            U8 _storageBuffer{ 0u };
        };
        static BindingSlotCounters s_bindingSlots;

        [[nodiscard]] static constexpr bool IsStorageBindingWithinLimit( const RenderAPI api, const U8 binding, const U32 limit ) noexcept
        {
            return api != RenderAPI::OpenGL || binding < limit;
        }

        static void RegisterSetLayoutBinding( DescriptorSetUsage usage, U8 slot, DescriptorSetBindingType type, ShaderStageVisibility visibility );
        static bool InitGLSW( RenderAPI renderingAPI, const Configuration& config );
        static bool InitShaderThread( RenderAPI renderingAPI, const Configuration& config );
        static void InitAtomLocations();
        static void HashShaderSources();
        [[nodiscard]] static Reflection::PushConstantsState DetectPushConstantsUsage( const string& source, RenderAPI renderAPI ) noexcept;

        static void EraseAtom(const U64 atomHash);
        static void EraseAtomLocked(const U64 atomHash);

        static void PreprocessIncludes( std::string_view name,
                                        string& sourceInOut,
                                        eastl::vector_set<U64>& foundAtomIDsInOut );
    protected:
        template <typename T>
        friend class ImplResourceLoader;

        const ShaderProgramDescriptor _descriptor;

    protected:
        friend class PlatformContext;
        static void OnThreadCreated( const GFXDevice& gfx, const size_t threadIndex, const std::thread::id& threadID );

    protected:
        vector<UniformBlockUploader> _uniformBlockBuffers;
        /// Written only while holding s_programLock exclusively; OnAtomChange reads it under the shared lock.
        eastl::vector_set<U64> _usedAtomIDs;

    protected:
        static std::atomic_int s_shaderCount;

        static I64 s_shaderFileWatcherID;

        /// Shaders loaded from files are kept as atoms
        static Mutex s_atomLock;
        static AtomMap s_atoms;

        //extra entry for "common" location
        static ResourcePath shaderAtomLocationPrefix[to_base( ShaderType::COUNT ) + 1];
        static Str<8> shaderAtomExtensionName[to_base( ShaderType::COUNT ) + 1];
        static U64 shaderAtomExtensionHash[to_base( ShaderType::COUNT ) + 1];

        static BindingSetData s_bindingsPerSet;
    };

    struct PerFileShaderData
    {
        string _programName{};
        vector<ShaderModuleDescriptor> _modules;
        ShaderProgram::ShaderLoadData _loadData;
    };

};  // namespace Divide

#endif //DVD_SHADER_PROGRAM_H_
