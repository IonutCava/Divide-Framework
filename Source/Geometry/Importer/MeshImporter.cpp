// Copyright (c) 2026 DIVIDE-Studio

#include "Headers/MeshImporter.h"
#include "Headers/DVDConverter.h"

#include "Geometry/Animations/Headers/AnimationUtils.h"
#include "Geometry/Material/Headers/SurfaceHeight.h"

#include "Core/Headers/ByteBuffer.h"
#include "Core/Headers/Configuration.h"
#include "Core/Headers/PlatformContext.h"
#include "Core/Time/Headers/ProfileTimer.h"
#include "Core/Resources/Headers/ResourceCache.h"

#include "Geometry/Shapes/Headers/Mesh.h"
#include "Geometry/Shapes/Headers/SubMesh.h"
#include "Utility/Headers/Localization.h"
#include "Utility/Headers/SourceIndex.h"
#include "Utility/Headers/XMLParser.h"

#include "Platform/Video/Headers/GFXDevice.h"
#include "Platform/File/Headers/FileManagement.h"
#include "Platform/Video/Buffers/VertexBuffer/Headers/VertexBuffer.h"

#include <bit>

namespace Divide {

namespace {
    constexpr U16 BYTE_BUFFER_VERSION = Import::GEOMETRY_CACHE_VERSION;
    static_assert(Import::MAX_LOD_LEVELS <= Object3D::MAX_GEOMETRY_PARTITIONS);
    const char* g_parsedAssetGeometryExt = "DVDGeom";
    const char* g_parsedAssetAnimationExt = "DVDAnim";

    constexpr std::string_view g_textureDependencyPrefix = "tex:";

    [[nodiscard]] ResourcePath SourceFilePath( const ResourcePath& modelPath, const string& relativeFile )
    {
        if ( relativeFile.starts_with( g_textureDependencyPrefix ) )
        {
            return ResourcePath{ relativeFile.substr( g_textureDependencyPrefix.size() ) };
        }
        return ResourcePath{ (std::filesystem::path{ modelPath.string() } / relativeFile.c_str()).generic_string() };
    }

    [[nodiscard]] size_t MinimumSubMeshRecordBytes()
    {
        static const size_t bytes = []
        {
            ByteBuffer probe;
            Import::SubMeshData{}.serialize( probe );
            return probe.bufferSize();
        }();
        return bytes;
    }

    /// Writes beside the entry and renames over it, so an interrupted write never leaves a truncated cache whose last
    /// byte happens to pass the trailing version check
    [[nodiscard]] bool DumpCacheFile( ByteBuffer& buffer, const ResourcePath& path, const std::string_view fileName )
    {
        const string tempName = Util::StringFormat( "{}.{:016x}.tmp", fileName, std::hash<std::thread::id>{}( std::this_thread::get_id() ) );
        if ( !buffer.dumpToFile( path, tempName ) )
        {
            auto ret = deleteFile( path, tempName );
            DIVIDE_UNUSED( ret );
            return false;
        }
        if ( movePath( path / tempName, path / fileName ) != FileError::NONE )
        {
            auto ret = deleteFile( path, tempName );
            DIVIDE_UNUSED( ret );
            return false;
        }
        return true;
    }
};

namespace Import::detail
{
    size_t MinimumAnimationRecordBytes()
    {
        static const size_t bytes = []
        {
            ByteBuffer probe;
            AnimEvaluator::save( AnimEvaluator{}, probe );
            return probe.bufferSize();
        }();
        return bytes;
    }

    bool AnimationCountFitsRemainingPayload( const size_t animationCount, const size_t payloadRemaining ) noexcept
    {
        if ( animationCount == 0u )
        {
            return true;
        }
        const size_t minBytes = MinimumAnimationRecordBytes();
        return minBytes > 0u && animationCount <= payloadRemaining / minBytes;
    }
}

namespace Import
{
    AlphaMode AlphaModeFromGLTF( const std::string_view alphaMode ) noexcept
    {
        if ( alphaMode == "MASK" )
        {
            return AlphaMode::CUTOUT;
        }
        if ( alphaMode == "BLEND" )
        {
            return AlphaMode::BLENDED;
        }
        return AlphaMode::SOLID;
    }
}

GeometryFormat GetGeometryFormatForExtension(const char* extension) noexcept
{
    if (Util::CompareIgnoreCase(extension, "3ds"))
    {
        return GeometryFormat::_3DS;
    }

    if (Util::CompareIgnoreCase(extension, "ase"))
    {
        return GeometryFormat::ASE;
    }

    if (Util::CompareIgnoreCase(extension, "fbx"))
    {
        return GeometryFormat::FBX;
    }

    if (Util::CompareIgnoreCase(extension, "md2"))
    {
        return GeometryFormat::MD2;
    }

    if (Util::CompareIgnoreCase(extension, "md5mesh"))
    {
        return GeometryFormat::MD5;
    }

    if (Util::CompareIgnoreCase(extension, "obj"))
    {
        return GeometryFormat::OBJ;
    }

    if (Util::CompareIgnoreCase(extension, "x"))
    {
        return GeometryFormat::X;
    }

    if (Util::CompareIgnoreCase(extension, "dae"))
    {
        return GeometryFormat::DAE;
    }

    if (Util::CompareIgnoreCase(extension, "gltf") ||
        Util::CompareIgnoreCase(extension, "glb"))
    {
        return GeometryFormat::GLTF;
    }

    if (Util::CompareIgnoreCase(extension, g_parsedAssetAnimationExt))
    {
        return GeometryFormat::DVD_ANIM;
    }

    if (Util::CompareIgnoreCase(extension, g_parsedAssetGeometryExt))
    {
        return GeometryFormat::DVD_GEOM;
    }

    return GeometryFormat::COUNT;
}

namespace Import
{
    string FlatGeometryCacheFileName( const ImportData& data )
    {
        // ImportData::_cacheName stays empty for a model without import settings: DVDConverter::Load keys on that.
        // A reversible encoding of separators grows past NAME_MAX for long paths; a digest stays fixed-width.
        const string name = data._cacheName.empty() ? string{ data.modelName().c_str() } : data._cacheName;
        return Util::StringFormat( "{:016x}", _ID( name.c_str() ) );
    }

    U16 GeometryCacheByteBufferVersion() noexcept
    {
        return BYTE_BUFFER_VERSION;
    }

    bool AnimationCacheMatches( const ImportData& data, const ResourcePath& cacheLocation, ByteBuffer& outBuffer )
    {
        // A zero source hash means the sources could not be pinned, so no cached clips can stand in for them
        if ( data._sourceHash == 0u )
        {
            return false;
        }

        const string saveFileName = Util::StringFormat( "{}.{}", FlatGeometryCacheFileName( data ), g_parsedAssetAnimationExt );
        if ( !outBuffer.loadFromFile( cacheLocation, saveFileName ) )
        {
            return false;
        }

        // Legacy/short payloads must return false without tripping ByteBuffer bounds on a U64 read.
        if ( outBuffer.bufferSize() < sizeof( U64 ) )
        {
            return false;
        }

        U64 signature = 0u;
        outBuffer >> signature;
        if ( signature != _ID( "DVDAnimId" ) )
        {
            return false;
        }

        if ( outBuffer.bufferSize() < sizeof( decltype( BYTE_BUFFER_VERSION ) ) )
        {
            return false;
        }

        auto animCacheVer = decltype( BYTE_BUFFER_VERSION ){ 0 };
        Str<256> cachedName{};
        ResourcePath cachedPath{};
        U64 cachedSourceHash = 0u;
        outBuffer >> animCacheVer;
        outBuffer >> cachedName;
        outBuffer >> cachedPath;
        if ( outBuffer.bufferSize() < sizeof( cachedSourceHash ) )
        {
            return false;
        }
        outBuffer >> cachedSourceHash;
        return animCacheVer == BYTE_BUFFER_VERSION &&
               cachedName == data.modelName() &&
               cachedPath == data.modelPath() &&
               cachedSourceHash == data._sourceHash;
    }

    bool AnimationCacheMatches( const ImportData& data, const ResourcePath& cacheLocation )
    {
        ByteBuffer unused;
        return AnimationCacheMatches( data, cacheLocation, unused );
    }

    bool ImportData::saveToFile([[maybe_unused]] PlatformContext& context, const ResourcePath& path, const std::string_view fileName)
    {
        ByteBuffer tempBuffer;
        DIVIDE_ASSERT(_vertexBuffer != nullptr);
        tempBuffer << BYTE_BUFFER_VERSION;
        tempBuffer << _ID("BufferEntryPoint");
        tempBuffer << _modelName;
        tempBuffer << _modelPath;
        tempBuffer << _useDualQuatAnimation;
        tempBuffer << _animationCount;
        tempBuffer << to_U32( _sourceFiles.size() );
        for ( const string& file : _sourceFiles )
        {
            tempBuffer << file;
        }
        tempBuffer << _sourceHash;

        if (_vertexBuffer->serialize(tempBuffer))
        {
            tempBuffer << to_U32(_subMeshData.size());
            for (const SubMeshData& subMesh : _subMeshData)
            {
                if (!subMesh.serialize(tempBuffer))
                {
                    return false;
                }
            }
            if (!_nodeData.serialize(tempBuffer))
            {
                return false;
            }

            // Animations are handled by the SceneAnimator I/O
            return DumpCacheFile(tempBuffer, path, Util::StringFormat("{}.{}", fileName, g_parsedAssetGeometryExt));
        }

        return false;
    }

    bool ImportData::loadFromFile(PlatformContext& context, const ResourcePath& path, const std::string_view fileName)
    {
        const Str<256> requestedName = _modelName;
        const ResourcePath requestedPath = _modelPath;

        ByteBuffer tempBuffer;
        if (tempBuffer.loadFromFile(path, Util::StringFormat( "{}.{}", fileName, g_parsedAssetGeometryExt ) ))
        {
            auto tempVer = decltype(BYTE_BUFFER_VERSION){0};
            if (tempBuffer.bufferSize() < sizeof( tempVer ))
            {
                return false;
            }
            tempBuffer >> tempVer;
            if (tempVer == BYTE_BUFFER_VERSION)
            {
                U64 signature = 0u;
                if (tempBuffer.bufferSize() < sizeof( signature ))
                {
                    return false;
                }
                tempBuffer >> signature;
                if (signature != _ID("BufferEntryPoint"))
                {
                    return false;
                }

                constexpr size_t kTrailer = sizeof( ByteBuffer::BUFFER_FORMAT_VERSION );
                const auto payloadRemaining = [&]( const ByteBuffer& buffer ) noexcept -> size_t
                {
                    const size_t remaining = buffer.bufferSize();
                    return remaining > kTrailer ? remaining - kTrailer : 0u;
                };

                Str<256> modelName{};
                ResourcePath modelPath{};
                if (payloadRemaining( tempBuffer ) == 0u)
                {
                    return false;
                }
                tempBuffer >> modelName;
                if (payloadRemaining( tempBuffer ) == 0u)
                {
                    return false;
                }
                tempBuffer >> modelPath;
                if ( modelName != requestedName || modelPath != requestedPath )
                {
                    // Flat cache names used to collide (a/b.gltf vs a_b.gltf). Refuse a warm hit that is not the
                    // mesh that was requested, and keep the caller's identity for the cold-path reimport.
                    return false;
                }

                bool useDualQuatAnimation = true;
                size_t animationCount = 0u;
                if (payloadRemaining( tempBuffer ) < sizeof( useDualQuatAnimation ) + sizeof( animationCount ))
                {
                    return false;
                }
                tempBuffer >> useDualQuatAnimation;
                tempBuffer >> animationCount;

                U32 sourceFileCount = 0u;
                if (payloadRemaining( tempBuffer ) < sizeof( sourceFileCount ))
                {
                    return false;
                }
                tempBuffer >> sourceFileCount;
                if (sourceFileCount > payloadRemaining( tempBuffer ))
                {
                    return false;
                }
                vector<string> sourceFiles;
                sourceFiles.reserve( sourceFileCount );
                for ( U32 i = 0u; i < sourceFileCount; ++i )
                {
                    if (payloadRemaining( tempBuffer ) == 0u)
                    {
                        return false;
                    }
                    string file;
                    tempBuffer >> file;
                    sourceFiles.emplace_back( MOV( file ) );
                }

                U64 storedHash = 0u;
                if (payloadRemaining( tempBuffer ) < sizeof( storedHash ))
                {
                    return false;
                }
                tempBuffer >> storedHash;
                _sourceFiles = MOV( sourceFiles );
                if (!hashSourceFiles( _sourceHash ) || storedHash != _sourceHash)
                {
                    _sourceFiles.clear();
                    _sourceHash = 0u;
                    return false;
                }

                ByteBuffer animationCache;
                if (animationCount > 0u)
                {
                    if (!animationCache.loadFromFile( path, Util::StringFormat( "{}.{}", fileName, g_parsedAssetAnimationExt ) ) ||
                        payloadRemaining( animationCache ) < sizeof( U64 ))
                    {
                        _sourceFiles.clear();
                        _sourceHash = 0u;
                        return false;
                    }
                    U64 animSignature = 0u;
                    animationCache >> animSignature;
                    if (animSignature != _ID( "DVDAnimId" ) ||
                        payloadRemaining( animationCache ) < sizeof( decltype( BYTE_BUFFER_VERSION ) ))
                    {
                        _sourceFiles.clear();
                        _sourceHash = 0u;
                        return false;
                    }
                    auto animCacheVer = decltype( BYTE_BUFFER_VERSION ){ 0 };
                    Str<256> cachedName{};
                    ResourcePath cachedPath{};
                    U64 cachedSourceHash = 0u;
                    animationCache >> animCacheVer;
                    animationCache >> cachedName;
                    animationCache >> cachedPath;
                    if (payloadRemaining( animationCache ) < sizeof( cachedSourceHash ) ||
                        animCacheVer != BYTE_BUFFER_VERSION ||
                        cachedName != requestedName ||
                        cachedPath != requestedPath)
                    {
                        _sourceFiles.clear();
                        _sourceHash = 0u;
                        return false;
                    }
                    animationCache >> cachedSourceHash;
                    if (cachedSourceHash != _sourceHash ||
                        !Import::detail::AnimationCountFitsRemainingPayload( animationCount, payloadRemaining( animationCache ) ))
                    {
                        _sourceFiles.clear();
                        _sourceHash = 0u;
                        return false;
                    }
                }

                if (payloadRemaining( tempBuffer ) == 0u)
                {
                    _sourceFiles.clear();
                    _sourceHash = 0u;
                    return false;
                }

                _modelName = MOV( modelName );
                _modelPath = MOV( modelPath );
                _useDualQuatAnimation = useDualQuatAnimation;
                _animationCount = animationCount;
                _animationCache = MOV( animationCache );
                _animations.reserve(_animationCount);

                _vertexBuffer = context.gfx().newVB(VertexBuffer::Descriptor{ ._name = _modelName });
                if (_vertexBuffer->deserialize(tempBuffer))
                {
                    U32 subMeshCount = 0;
                    if (payloadRemaining( tempBuffer ) < sizeof( subMeshCount ))
                    {
                        _vertexBuffer.reset();
                        _animationCount = 0u;
                        _animationCache.clear();
                        return false;
                    }
                    tempBuffer >> subMeshCount;
                    const size_t minSubMeshBytes = MinimumSubMeshRecordBytes();
                    if (subMeshCount > payloadRemaining( tempBuffer ) / minSubMeshBytes)
                    {
                        _vertexBuffer.reset();
                        _animationCount = 0u;
                        _animationCache.clear();
                        return false;
                    }
                    _subMeshData.resize(subMeshCount);
                    for (SubMeshData& subMesh : _subMeshData)
                    {
                        if (!subMesh.deserialize(tempBuffer))
                        {
                            DIVIDE_UNEXPECTED_CALL();
                        }
                    }

                    if (!_nodeData.deserialize(tempBuffer))
                    {
                        DIVIDE_UNEXPECTED_CALL();
                    }

                    _loadedFromFile = true;
                    return true;
                }

                _animationCount = 0u;
                _animationCache.clear();
            }
        }

        return false;
    }

    bool SubMeshData::serialize(ByteBuffer& dataOut) const
    {
        dataOut << _name;
        dataOut << _index;
        dataOut << _boneCount;
        dataOut << _lodCount;
        dataOut << _partitionIDs;
        dataOut << _minPos;
        dataOut << _maxPos;
        for (const auto& triangle : _triangles)
        {
            dataOut << triangle;
        }

        return _material.serialize(dataOut);
    }

    bool SubMeshData::deserialize(ByteBuffer& dataIn)
    {
        dataIn >> _name;
        dataIn >> _index;
        dataIn >> _boneCount;
        dataIn >> _lodCount;
        dataIn >> _partitionIDs;
        dataIn >> _minPos;
        dataIn >> _maxPos;
        for (auto& triangle : _triangles)
        {
            dataIn >> triangle;
        }

        return _material.deserialize(dataIn);
    }

    bool MaterialData::serialize(ByteBuffer& dataOut) const
    {
        dataOut << _ignoreTexDiffuseAlpha;
        dataOut << _doubleSided;
        dataOut << to_U32(_alphaMode);
        dataOut << _index;
        dataOut << _name;
        dataOut << to_U32(_shadingMode);
        dataOut << to_U32(_bumpMethod);
        dataOut << baseColour();
        dataOut << emissive();
        dataOut << ambient();
        dataOut << specular();
        dataOut << specGloss();
        dataOut << dielectricSpecularColour();
        dataOut << dielectricSpecularFactor();
        dataOut << ior();
        dataOut << CLAMPED_01(metallic());
        dataOut << CLAMPED_01(roughness());
        dataOut << CLAMPED_01(parallaxFactor());
        dataOut << normalScale();
        dataOut << occlusionStrength();
        dataOut << alphaCutoff();
        dataOut << transmission();
        for (const TextureEntry& texture : _textures)
        {
            if (!texture.serialize(dataOut))
            {
                DIVIDE_UNEXPECTED_CALL();
            }
        }

        return true;
    }

    bool MaterialData::deserialize(ByteBuffer& dataIn)
    {
        FColour3 tempColourRGB = {};
        FColour4 tempColourRGBA = {};
        SpecularGlossiness tempSG = {};
        U32 temp = {};
        F32 temp2 = {};

        dataIn >> _ignoreTexDiffuseAlpha;
        dataIn >> _doubleSided;
        dataIn >> temp; _alphaMode = temp < to_U32(AlphaMode::COUNT) ? static_cast<AlphaMode>(temp) : AlphaMode::FROM_CONTENT;
        dataIn >> _index;
        dataIn >> _name;
        dataIn >> temp; _shadingMode = static_cast<ShadingMode>(temp);
        dataIn >> temp; _bumpMethod = static_cast<BumpMethod>(temp);
        dataIn >> tempColourRGBA; baseColour(tempColourRGBA);
        dataIn >> tempColourRGB;  emissive(tempColourRGB);
        dataIn >> tempColourRGB;  ambient(tempColourRGB);
        dataIn >> tempColourRGB;  specular(tempColourRGB);
        dataIn >> tempSG; specGloss(tempSG);
        dataIn >> tempColourRGB;  dielectricSpecularColour(tempColourRGB);
        dataIn >> temp2; dielectricSpecularFactor(temp2);
        dataIn >> temp2; ior(temp2);
        dataIn >> temp2; metallic(temp2);
        dataIn >> temp2; roughness(temp2);
        dataIn >> temp2; parallaxFactor(temp2);
        dataIn >> temp2; normalScale(temp2);
        dataIn >> temp2; occlusionStrength(temp2);
        dataIn >> temp2; alphaCutoff(temp2);
        dataIn >> temp2; transmission(temp2);
        for (TextureEntry& texture : _textures)
        {
            if (!texture.deserialize(dataIn))
            {
                DIVIDE_UNEXPECTED_CALL();
            }
        }

        return true;
    }

    bool OpacityRepeatsAlbedo(const MaterialData& material) noexcept
    {
        const TextureEntry& albedo = material._textures[to_base(TextureSlot::UNIT0)];
        const TextureEntry& opacity = material._textures[to_base(TextureSlot::OPACITY)];

        return !material.ignoreTexDiffuseAlpha() &&
               !opacity.textureName().empty() &&
               albedo.operation() != TextureOperation::NONE &&
               opacity.operation() != TextureOperation::NONE &&
               albedo.textureName() == opacity.textureName() &&
               albedo.texturePath() == opacity.texturePath() &&
               albedo.wrapU() == opacity.wrapU() &&
               albedo.wrapV() == opacity.wrapV() &&
               albedo.wrapW() == opacity.wrapW() &&
               albedo.uvSet() == opacity.uvSet() &&
               albedo.uvTransform() == opacity.uvTransform();
    }

    bool AlbedoAlphaCanReplaceOpacity(const GFXImageFormat albedoBaseFormat, const bool albedoHasTransparency) noexcept
    {
        return albedoHasTransparency && NumChannels(albedoBaseFormat) == 4u;
    }

    bool TextureEntry::serialize(ByteBuffer& dataOut) const
    {
        dataOut << _textureName;
        dataOut << _texturePath;
        dataOut << _srgb;
        dataOut << _isNormalMap;
        dataOut << _alphaForTransparency;
        dataOut << to_U32(_wrapU);
        dataOut << to_U32(_wrapV);
        dataOut << to_U32(_wrapW);
        dataOut << to_U32(_minFilter);
        dataOut << to_U32(_magFilter);
        dataOut << to_U32(_mipSampling);
        dataOut << to_U32(_operation);
        dataOut << _uvTransform._offset;
        dataOut << _uvTransform._scale;
        dataOut << _uvTransform._rotation;
        dataOut << to_U8( _uvTransform._space );
        dataOut << _uvSet;
        return true;
    }

    bool TextureEntry::deserialize(ByteBuffer& dataIn)
    {
        U32 data = 0u;
        U8 space = 0u;
        dataIn >> _textureName;
        dataIn >> _texturePath;
        dataIn >> _srgb;
        dataIn >> _isNormalMap;
        dataIn >> _alphaForTransparency;
        dataIn >> data; _wrapU = static_cast<TextureWrap>(data);
        dataIn >> data; _wrapV = static_cast<TextureWrap>(data);
        dataIn >> data; _wrapW = static_cast<TextureWrap>(data);
        dataIn >> data; _minFilter = static_cast<TextureFilter>(data);
        dataIn >> data; _magFilter = static_cast<TextureFilter>(data);
        dataIn >> data; _mipSampling = static_cast<TextureMipSampling>(data);
        dataIn >> data; _operation = static_cast<TextureOperation>(data);
        dataIn >> _uvTransform._offset;
        dataIn >> _uvTransform._scale;
        dataIn >> _uvTransform._rotation;
        dataIn >> space; _uvTransform._space = static_cast<UVTransformSpace>(space);
        dataIn >> _uvSet;
        return true;
    }
};
    bool Import::ImportData::hashSourceFiles( U64& hashOut ) const
    {
        hashOut = 0u;
        if ( _sourceFiles.empty() )
        {
            return false;
        }

        U64 combined = 0u;
        bool haveRequiredFile = false;
        for ( const string& file : _sourceFiles )
        {
            const bool textureDependency = file.starts_with( g_textureDependencyPrefix );
            U64 fileHash = 0u;
            const ResourcePath filePath = SourceFilePath( _modelPath, file );
            const bool hashed = SourceIndex::ContentHash( filePath, fileHash ) && fileHash != 0u;
            if ( textureDependency )
            {
                // Only a confirmed absence may stand in for a recorded miss; an unreadable file could be the preferred match
                if ( !hashed && fileExists( filePath ) )
                {
                    return false;
                }
                // Missing textures still participate so creating them later invalidates the cache
                const U64 pathID = _ID( file.c_str() );
                const U64 mixed = pathID ^ (hashed ? fileHash : 0u);
                combined = combined == 0u ? mixed : (combined ^ pathID ^ (hashed ? fileHash : 0u)) * prime_64_const;
                continue;
            }
            if ( !hashed )
            {
                return false;
            }
            haveRequiredFile = true;
            combined = combined == 0u ? fileHash : (combined ^ fileHash) * prime_64_const;
        }

        hashOut = combined;
        return haveRequiredFile && combined != 0u;
    }

    bool MeshImporter::loadMeshDataFromFile( PlatformContext& context, Import::ImportData& dataOut, const bool forceCold )
    {
        const ResourcePath settingsPath = dataOut.modelPath() / Util::StringFormat( "{}.import.xml", dataOut.modelName() );
        if ( fileExists( settingsPath ) )
        {
            XML::detail::SerializerContext settingsFile;
            const string settingsName = Util::StringFormat( "{}.import.xml", dataOut.modelName() );
            if ( !settingsFile.read( dataOut.modelPath(), settingsName.c_str(), "import" ) )
            {
                return false;
            }
            const XML::Node settings = settingsFile.rootNode();
            const std::optional<U32> version = settings.tryAttribute<U32>( "version" );
            if ( !version.has_value() )
            {
                Console::errorfn( LOCALE_STR( "ERROR_IMPORTER_FAILED_READ_MESH_IMPORT_SETTINGS_MISSING" ), settingsPath );
                return false;
            }
            if ( *version != 1u )
            {
                Console::errorfn( LOCALE_STR( "ERROR_IMPORTER_UNSUPPORTED_MESH_IMPORT_SETTINGS_VERSION" ), settingsPath );
                return false;
            }

            const XML::Node rotation = settings.child( "rotation" );
            dataOut._importRotationDegrees = {
                rotation.attribute( "x", 0.f ),
                rotation.attribute( "y", 0.f ),
                rotation.attribute( "z", 0.f )
            };
            dataOut._importScale = settings.child( "scale" ).value( 1.f );
            dataOut._cacheName = Util::StringFormat( "{}.normalized-v2-{:08x}-{:08x}-{:08x}-{:08x}",
                dataOut.modelName(), std::bit_cast<U32>( dataOut._importRotationDegrees.x ),
                std::bit_cast<U32>( dataOut._importRotationDegrees.y ),
                std::bit_cast<U32>( dataOut._importRotationDegrees.z ),
                std::bit_cast<U32>( dataOut._importScale ) );

            if ( const U32 namelessEntries = Animation::ReadHitVolumeTable( settings, dataOut._hitVolumes ); namelessEntries > 0u )
            {
                Console::warnfn( LOCALE_STR( "WARN_IMPORTER_MESH_IMPORT_SETTINGS_HITVOLUMES_BONE_ENTRIES" ), settingsPath, namelessEntries );
            }
        }
        const string cacheFileName = FlatGeometryCacheFileName( dataOut );
        const std::string_view cacheName{ cacheFileName };
        Time::ProfileTimer importTimer = {};
        importTimer.start();

        bool success = false;
        dataOut._animationCache.clear();
        if (forceCold ||
            !context.config().debug.cache.enabled ||
            !context.config().debug.cache.geometry ||
            !dataOut.loadFromFile( context, Paths::g_geometryCacheLocation, cacheName ) )
        {
            Console::printfn(LOCALE_STR("MESH_NOT_LOADED_FROM_FILE"), dataOut.modelName());

            if (DVDConverter::Load(context, dataOut))
            {
                // _sourceHash is the Assimp snapshot hash from Load; do not rehash the files (they may have changed)
                if ( dataOut._sourceHash == 0u || dataOut._sourceFiles.empty() )
                {
                    Console::errorfn( LOCALE_STR( "ERROR_IMPORTER_SOURCE_FILES_MESH_CANNOT_BE_HASHED" ), dataOut.modelName() );
                    dataOut._sourceHash = 0u;
                }
                else if (dataOut.saveToFile(context, Paths::g_geometryCacheLocation, cacheName))
                {
                    Console::printfn(LOCALE_STR("MESH_SAVED_TO_FILE"), dataOut.modelName());
                }
                else
                {
                    Console::printfn(LOCALE_STR("MESH_NOT_SAVED_TO_FILE"), dataOut.modelName());
                    // Keep the in-memory import, but do not publish a .DVDAnim that would
                    // pair with a still-readable older .DVDGeom on the next load.
                    dataOut._publishAnimationCache = false;
                }
                success = true;
            }
        }
        else 
        {
            Console::printfn(LOCALE_STR("MESH_LOADED_FROM_FILE"), dataOut.modelName());
            dataOut.fromFile(true);
            success = true;
        }

        importTimer.stop();
        Console::d_printfn(LOCALE_STR("LOAD_MESH_TIME"),
                           dataOut.modelName(),
                           Time::MicrosecondsToMilliseconds<F32>(importTimer.get()));

        return success;
    }

    ResourceDescriptor<SubMesh> Import::SubMeshDescriptor( const SubMeshData& data,
                                                           const U64 ownerHash,
                                                           const U8 boneCount )
    {
        ResourceDescriptor<SubMesh> descriptor( data.name().c_str() );
        // Submeshes hold a pointer to their owner's geometry. Keep the entire owner hash in the cache key.
        descriptor.ID( to_U32( ownerHash >> 32u ) );
        descriptor.data( { boneCount, data._index, to_U32( ownerHash & U32_MAX ) } );
        return descriptor;
    }

    F32 MeshImporter::measureSkinBoundsPadding( PlatformContext& context, const SceneAnimator& animator, const std::span<const VertexBuffer::Vertex> vertices )
    {
        if ( !animator.useDualQuaternion() )
        {
            return 0.f;
        }

        struct Pose
        {
            const BoneMatrices* _matrices = nullptr;
            const BoneQuaternions* _quaternions = nullptr;
            F32 _overshoot = 0.f;
        };

        vector<Pose> poses;
        for ( const auto& clip : animator.animations() )
        {
            const AnimEvaluator& evaluator = *clip;
            DIVIDE_ASSERT( evaluator.transQuaternions().size() == evaluator.transformMatrices().size() );
            for ( size_t frame = 0u; frame < evaluator.transformMatrices().size(); ++frame )
            {
                poses.push_back( { ._matrices    = &evaluator.transformMatrices()[frame],
                                   ._quaternions = &evaluator.transQuaternions()[frame] } );
            }
        }

        const auto measure = [&poses, vertices]( const U32 start, const U32 end )
        {
            for ( U32 i = start; i < end; ++i )
            {
                Pose& pose = poses[i];
                for ( const VertexBuffer::Vertex& vertex : vertices )
                {
                    const F32 overshoot = Animation::DualQuaternionOvershoot( vertex._position,
                                                                              vertex._indices,
                                                                              vertex._weights,
                                                                              { pose._matrices->data(), pose._matrices->size() },
                                                                              { pose._quaternions->data(), pose._quaternions->size() } );
                    pose._overshoot = std::max( pose._overshoot, overshoot );
                }
            }
        };

        constexpr size_t MIN_PARALLEL_VERTICES = 1u << 16u;

        const U32 poseCount = to_U32( poses.size() );
        if ( poses.size() * vertices.size() < MIN_PARALLEL_VERTICES )
        {
            measure( 0u, poseCount );
        }
        else
        {
            Parallel_For( context.taskPool( TaskPoolType::ASSET_LOADER ),
                          ParallelForDescriptor{ ._iterCount = poseCount, ._partitionSize = 8u },
                          measure );
        }

        F32 ret = 0.f;
        for ( const Pose& pose : poses )
        {
            ret = std::max( ret, pose._overshoot );
        }
        return ret;
    }

    void MeshImporter::buildSkinBounds( PlatformContext& context,
                                        const SceneAnimator& animator,
                                        const std::span<const VertexBuffer::Vertex> vertices,
                                        const Import::SubMeshData& subMeshData,
                                        SubMesh& subMeshInOut )
    {
        const Animation::Skeleton& skeleton = animator.skeleton();
        if ( skeleton.empty() )
        {
            return;
        }

        // Every level of detail draws with the same bounds
        Animation::SkinBoundsBuilder builder( skeleton.inverseBind() );
        for ( const auto& triangles : subMeshData._triangles )
        {
            for ( const uint3& triangle : triangles )
            {
                for ( U8 i = 0u; i < 3u; ++i )
                {
                    const VertexBuffer::Vertex& vertex = vertices[triangle[i]];
                    builder.add( vertex._position, vertex._indices, vertex._weights );
                }
            }
        }

        Animation::SkinBounds bounds;
        const vector<U64>& hitTags = animator.jointBounds()._hitTags;
        builder.finish( animator.skinBoundsPadding(), { hitTags.data(), hitTags.size() }, bounds );

        const vector<Animation::AnimationClip>& clips = animator.clips();
        // Without sampled clips, characters show the baked frames
        const bool hasSampledClips = clips.size() == animator.animations().size();
        bounds._clipBounds.resize( animator.animations().size() );
        Parallel_For( context.taskPool( TaskPoolType::ASSET_LOADER ),
                      ParallelForDescriptor{ ._iterCount = to_U32( bounds._clipBounds.size() ), ._partitionSize = 1u },
                      [&bounds, &animator, &skeleton, &clips, hasSampledClips]( const U32 start, const U32 end )
                      {
                          for ( U32 i = start; i < end; ++i )
                          {
                              BoundingBox& clipBounds = bounds._clipBounds[i];
                              if ( hasSampledClips )
                              {
                                  clipBounds = Animation::ClipSkinBounds( bounds, skeleton, clips[i] );
                                  continue;
                              }

                              clipBounds.reset();
                              for ( U32 frame = 0u; frame < animator.frameCount( i ); ++frame )
                              {
                                  const BoneMatrices& palette = animator.transformMatrices( i, frame );
                                  clipBounds.add( Animation::PoseSkinBounds( bounds, { palette.data(), palette.size() } ) );
                              }
                          }
                      } );
        bounds._blendBounds = Animation::BlendSkinBounds( bounds, skeleton, { clips.data(), clips.size() } );
        Attorney::SubMeshMeshImporter::setSkinBounds( subMeshInOut, MOV( bounds ) );
    }

    bool MeshImporter::loadAnimations( PlatformContext& context,
                                       SceneAnimator& animator,
                                       Import::ImportData& data,
                                       const std::span<const VertexBuffer::Vertex> vertices )
    {
        if ( !data._animationCache.bufferEmpty() )
        {
            // Consume bytes ImportData::loadFromFile validated (header already read). Do not reopen the
            // .DVDAnim file: a concurrent recook can remove or replace it between validation and use.
            animator.load( context, data._animationCache );
            return true;
        }

        if ( data.fromFile() )
        {
            Console::errorfn( LOCALE_STR( "ERROR_IMPORTER_CACHED_MESH_HAS_ANIMATIONS_BUT_NO" ),
                              data.modelName() );
            return false;
        }

        // We lose ownership of animations here ...
        Attorney::SceneAnimatorMeshImporter::registerAnimations( animator, data._animations );
        DIVIDE_ASSERT( data._animations.empty() );

        DIVIDE_EXPECTED_CALL( animator.init( context, MOV( data._skeleton ) ) );
        Attorney::SceneAnimatorMeshImporter::skinBoundsPadding( animator, measureSkinBoundsPadding( context, animator, vertices ) );

        if ( !data._publishAnimationCache )
        {
            Console::errorfn( LOCALE_STR( "ERROR_IMPORTER_SKIPPING_ANIMATION_CACHE_PUBLISH_BECAUSE_GEOMETRY" ),
                              data.modelName() );
            return true;
        }

        // Like the geometry cache, clips from sources that could not be hashed are never published
        if ( data._sourceHash == 0u )
        {
            return true;
        }

        // Animation payload versioning is handled internally; the outer header binds the file to this model and its sources.
        const string saveFileName = Util::StringFormat( "{}.{}", Import::FlatGeometryCacheFileName( data ), g_parsedAssetAnimationExt );
        ByteBuffer saveBuffer;
        saveBuffer << _ID( "DVDAnimId" );
        saveBuffer << BYTE_BUFFER_VERSION;
        saveBuffer << data.modelName();
        saveBuffer << data.modelPath();
        saveBuffer << data._sourceHash;
        animator.save( context, saveBuffer );
        if ( !DumpCacheFile( saveBuffer, Paths::g_geometryCacheLocation, saveFileName ) )
        {
            Console::errorfn( LOCALE_STR( "ERROR_ANIMATION_CACHE_WRITE" ), Paths::g_geometryCacheLocation / saveFileName );
        }

        return true;
    }

    void MeshImporter::buildJointBounds( SceneAnimator& animator, const VertexBuffer& vertexBuffer, const Import::ImportData& importData )
    {
        const Animation::Skeleton& skeleton = animator.skeleton();
        if ( skeleton.empty() )
        {
            return;
        }

        Animation::JointBoundsBuilder builder( skeleton.inverseBind() );
        for ( const VertexBuffer::Vertex& vertex : vertexBuffer.getVertices() )
        {
            builder.add( vertex._position, vertex._indices, vertex._weights );
        }

        Animation::JointBounds bounds;
        builder.finish( bounds );

        const Animation::HitVolumeTagReport report = Animation::ResolveHitVolumeTags( skeleton, importData._hitVolumes, bounds );
        for ( const string& bone : report._unknownBones )
        {
            if ( animator.boneByNameHash( _ID( bone.c_str() ) ) != nullptr )
            {
                Console::warnfn( LOCALE_STR( "WARN_IMPORTER_MESH_IMPORT_SETTINGS_TAG_BONE_WHICH" ), importData.modelName(), bone );
            }
            else
            {
                Console::warnfn( LOCALE_STR( "WARN_IMPORTER_MESH_IMPORT_SETTINGS_TAG_BONE_WHICH_2" ), importData.modelName(), bone );
            }
        }
        for ( const string& bone : report._bonesWithoutHitVolume )
        {
            Console::warnfn( LOCALE_STR( "WARN_IMPORTER_MESH_IMPORT_SETTINGS_TAG_BONE_WHICH_3" ), importData.modelName(), bone );
        }

        size_t sampleCount = 0u, clipBytes = 0u;
        for ( const Animation::AnimationClip& clip : animator.clips() )
        {
            sampleCount += clip.sampleCount();
            clipBytes += clip.byteSize();
        }

        Console::printfn( LOCALE_STR( "LOG_IMPORTER_SKELETAL_ANIMATION_JOINTS_BEFORE_PRUNING_PALETTE" ),
                          importData.modelName(), skeleton.jointCount(), animator.skeletonSourceNodeCount(), skeleton.paletteSize(),
                          animator.clips().size(), sampleCount, clipBytes, bounds.hitVolumeCount(), bounds._unweightedVertexCount, animator.skinBoundsPadding() );

        Attorney::SceneAnimatorMeshImporter::jointBounds( animator, MOV( bounds ) );
    }

    bool MeshImporter::loadMesh( PlatformContext& context, ResourcePtr<Mesh> mesh )
    {
        Time::ProfileTimer importTimer;
 
        importTimer.start();
        Import::ImportData tempMeshData( mesh->assetLocation(), mesh->assetName() );
        if (!MeshImporter::loadMeshDataFromFile( context, tempMeshData ))
        {
            return false;
        }

        // Geometry cache keeps only an animation count; Assimp skeleton/clips live in DVDAnim or a cold import.
        // A warm geometry hit already validated its DVDAnim payload and retained it, so the animator reads those
        // checked bytes instead of reopening the file. A cold import carries fresh clips. A warm hit without a
        // retained payload must cold-reimport before geometry is published on the mesh.
        bool haveAnimationCache = false;
        if ( tempMeshData._animationCount > 0u && tempMeshData.loadedFromFile() )
        {
            haveAnimationCache = !tempMeshData._animationCache.bufferEmpty();
            if ( !haveAnimationCache )
            {
                const string cacheStem = Import::FlatGeometryCacheFileName( tempMeshData );
                const FileError removeAnim = deleteFile( Paths::g_geometryCacheLocation,
                                                         Util::StringFormat( "{}.{}", cacheStem, g_parsedAssetAnimationExt ) );
                DIVIDE_UNUSED( removeAnim );

                Import::ImportData freshData( mesh->assetLocation(), mesh->assetName() );
                if ( !MeshImporter::loadMeshDataFromFile( context, freshData, true ) )
                {
                    return false;
                }
                tempMeshData = MOV( freshData );
            }
        }

        const AttributeMap attributes = tempMeshData._vertexBuffer->generateAttributeMap();

        Attorney::MeshImporter::geometryBuffer(*mesh, tempMeshData._vertexBuffer);
        DIVIDE_ASSERT(mesh->geometryBuffer() != nullptr && tempMeshData._vertexBuffer == nullptr);

        mesh->renderState().drawState(true);
        mesh->setAnimationCount(tempMeshData._animationCount, tempMeshData._useDualQuatAnimation);
        std::atomic_uint taskCounter(0u);

        vector<std::pair<SubMesh*, const Import::SubMeshData*>> skinnedSubMeshes;
        for (const Import::SubMeshData& subMeshData : tempMeshData._subMeshData)
        {
            const size_t boneCount = tempMeshData._animationCount > 0u ? subMeshData._boneCount : 0u;
            const SkinningMode skinningMode = boneCount == 0u
                                                         ? SkinningMode::COUNT
                                                         : tempMeshData._useDualQuatAnimation 
                                                                            ? SkinningMode::DUAL_QUAT
                                                                            : SkinningMode::MATRIX;
            
            const auto descriptor = Import::SubMeshDescriptor( subMeshData,
                                                               mesh->descriptorHash(),
                                                               to_U8( boneCount ) );
            Handle<SubMesh> tempSubMeshHandle = CreateResource( descriptor );

            SubMesh* tempSubMesh = Get(tempSubMeshHandle);
            // it may already be loaded
            if (!tempSubMesh->parentMesh())
            {
                Attorney::MeshImporter::addSubMesh(*mesh, tempSubMeshHandle, subMeshData._index);
                Attorney::SubMeshMesh::setParentMesh( *tempSubMesh, mesh );
                if ( boneCount > 0u )
                {
                    skinnedSubMeshes.emplace_back( tempSubMesh, &subMeshData );
                }

                for (U8 lod = 0u, j = 0u; lod < subMeshData._lodCount; ++lod)
                {
                    if (!subMeshData._triangles[lod].empty())
                    {
                        tempSubMesh->setGeometryPartitionID(j, subMeshData._partitionIDs[j]);
                        tempSubMesh->addTriangles(subMeshData._partitionIDs[j], subMeshData._triangles[j]);
                        ++j;
                    }
                }

                Attorney::SubMeshMeshImporter::setBoundingBox(*tempSubMesh, subMeshData._minPos, subMeshData._maxPos);

                if (tempSubMesh->getMaterialTemplate() == INVALID_HANDLE<Material>)
                {
                    tempSubMesh->setMaterialTemplate(loadSubMeshMaterial(*mesh, subMeshData._material, tempMeshData.fromFile(), skinningMode, taskCounter), attributes );
                }
            }
        }

        Attorney::MeshImporter::setNodeData(*mesh, tempMeshData._nodeData);

        if ( tempMeshData._animationCount > 0u )
        {
            SceneAnimator* animator = mesh->getAnimator();
            DIVIDE_ASSERT(animator != nullptr);

            // Warm geom without Assimp clips is handled above by forcing a cold reimport.
            DIVIDE_ASSERT( haveAnimationCache || !tempMeshData.loadedFromFile() );
            DIVIDE_UNUSED( haveAnimationCache );

            const auto& vertexData = mesh->geometryBuffer()->getVertices();
            const std::span<const VertexBuffer::Vertex> vertices{ vertexData.data(), vertexData.size() };
            if ( !loadAnimations( context, *animator, tempMeshData, vertices ) )
            {
                return false;
            }

            buildJointBounds( *animator, *mesh->geometryBuffer(), tempMeshData );
            for ( const auto& [subMesh, subMeshData] : skinnedSubMeshes )
            {
                buildSkinBounds( context, *animator, vertices, *subMeshData, *subMesh );
            }
        }

        WAIT_FOR_CONDITION(taskCounter.load() == 0);

        importTimer.stop();
        Console::d_printfn(LOCALE_STR("PARSE_MESH_TIME"),
                           tempMeshData.modelName(),
                           Time::MicrosecondsToMilliseconds<F32>(importTimer.get()));

        return true;
    }

    Handle<Material> MeshImporter::loadSubMeshMaterial( const Mesh& mesh, const Import::MaterialData& importData, const bool loadedFromCache, const SkinningMode skinningMode, std::atomic_uint& taskCounter)
    {
        // Material names repeat between models ("Material", "Default") and inside one model: the model file and the
        // material's index make the resource unique, while submeshes that use the same material still share it.
        // Resolved UV sets participate too: a shared Assimp material can fall back per primitive when only some meshes
        // carry the sampled set, and those resolved mappings must not share one runtime material.
        size_t materialIdentity = importData.index();
        for ( U8 i = 0u; i < to_U8( TextureSlot::COUNT ); ++i )
        {
            const Import::TextureEntry& tex = importData._textures[i];
            if ( !tex.textureName().empty() )
            {
                Util::Hash_combine( materialIdentity, i, tex.uvSet() );
            }
        }

        ResourceDescriptor<Material> materialDescriptor( importData.name().c_str() );
        materialDescriptor.assetLocation( mesh.assetLocation() );
        materialDescriptor.assetName( mesh.assetName() );
        const U64 wideIdentity = materialIdentity;
        materialDescriptor.ID( to_U32( (wideIdentity ^ (wideIdentity >> 32u)) & U32_MAX ) );

        bool wasInCache = false;
        Handle<Material> tempMaterialHandle = CreateResource( materialDescriptor, wasInCache );
        if (wasInCache)
        {
            return tempMaterialHandle;
        }

        ResourcePtr<Material> tempMaterial = Get(tempMaterialHandle);

        if (!loadedFromCache)
        {
            tempMaterial->ignoreXMLData(true);
        }

        tempMaterial->properties().skinningMode(skinningMode);
        tempMaterial->properties().emissive(importData.emissive());
        tempMaterial->properties().ambient(importData.ambient());
        tempMaterial->properties().specular(importData.specular());
        tempMaterial->properties().specGloss(importData.specGloss());
        tempMaterial->properties().metallic(importData.metallic());
        tempMaterial->properties().roughness(importData.roughness());
        tempMaterial->properties().parallaxFactor(importData.parallaxFactor());
        tempMaterial->properties().normalScale(importData.normalScale());
        tempMaterial->properties().occlusionStrength(importData.occlusionStrength());
        tempMaterial->properties().alphaCutoff(importData.alphaCutoff());
        tempMaterial->properties().transmission(importData.transmission());
        if ( importData.transmission() > 0.f )
        {
            Console::warnfn( LOCALE_STR( "MATERIAL_TRANSMISSION_BLEND_FALLBACK" ), importData.name().c_str(), importData.transmission() );
        }
        tempMaterial->properties().dielectricSpecular(MaterialExtensions::DielectricSpecular{
            ._colour = importData.dielectricSpecularColour(),
            ._factor = importData.dielectricSpecularFactor(),
            ._ior = importData.ior()
        });

        tempMaterial->properties().baseColour(importData.baseColour());
        tempMaterial->properties().ignoreTexDiffuseAlpha(importData.ignoreTexDiffuseAlpha());
        tempMaterial->properties().shadingMode(importData.shadingMode());
        tempMaterial->properties().bumpMethod(importData.bumpMethod());
        tempMaterial->properties().doubleSided(importData.doubleSided());
        tempMaterial->properties().multipliesByVertexColour(true);

        const Import::AlphaMode alphaMode = importData.alphaMode();
        if ( alphaMode == Import::AlphaMode::SOLID )
        {
            tempMaterial->properties().toggleTransparency( false );
        }
        else if ( alphaMode == Import::AlphaMode::CUTOUT )
        {
            tempMaterial->properties().toggleTransparency( true );
            tempMaterial->properties().alphaTested( true );
        }
        else if ( alphaMode == Import::AlphaMode::BLENDED )
        {
            tempMaterial->properties().toggleTransparency( true );
            tempMaterial->properties().alphaTested( false );
        }
        else if ( alphaMode == Import::AlphaMode::FROM_CONTENT )
        {
            tempMaterial->properties().alphaModeFromContent( true );
        }

        SamplerDescriptor textureSampler = {};

        TextureDescriptor textureDescriptor
        {
            ._texType = TextureType::TEXTURE_2D_ARRAY
        };

        const bool opacityRepeatsAlbedo = Import::OpacityRepeatsAlbedo(importData);
        Handle<Texture> albedoTexture = INVALID_HANDLE<Texture>;

        for (U32 i = 0; i < to_base(TextureSlot::COUNT); ++i)
        {
            const Import::TextureEntry& tex = importData._textures[i];
            if (i == to_base(TextureSlot::OPACITY) && opacityRepeatsAlbedo && albedoTexture != INVALID_HANDLE<Texture>)
            {
                const ResourcePtr<Texture> albedo = Get(albedoTexture);
                if (albedo != nullptr && Import::AlbedoAlphaCanReplaceOpacity(albedo->descriptor()._baseFormat, albedo->hasTransparency()))
                {
                    tempMaterial->properties().albedoAlphaIsOpacity(true);
                    continue;
                }
            }

            if (!tex.textureName().empty())
            {
                textureSampler._wrapU = tex.wrapU();
                textureSampler._wrapV = tex.wrapV();
                textureSampler._wrapW = tex.wrapW();
                textureSampler._minFilter = tex.minFilter();
                textureSampler._magFilter = tex.magFilter();
                textureSampler._mipSampling = tex.mipSampling();
                textureSampler._anisotropyLevel = Import::UsesAnisotropy( tex.minFilter(), tex.magFilter() ) ? SamplerDescriptor{}._anisotropyLevel : 0u;

                textureDescriptor._packing = tex.srgb() ? GFXImagePacking::NORMALIZED_SRGB
                                                      : GFXImagePacking::NORMALIZED;

                textureDescriptor._textureOptions._isNormalMap = tex.isNormalMap();
                textureDescriptor._textureOptions._alphaChannelTransparency = tex.alphaForTransparency();
                textureDescriptor._textureOptions._alphaCutoff = tex.alphaForTransparency() ? importData.alphaCutoff() : Config::ALPHA_DISCARD_THRESHOLD;

                const bool height = i == to_base( TextureSlot::HEIGHTMAP );
                ResourceDescriptor<Texture> texture( tex.textureName(), height ? SurfaceHeightDescriptor() : textureDescriptor );
                texture.assetName(tex.textureName());
                texture.assetLocation(tex.texturePath());
                // No need to fire off additional threads just to wait on the result immediately after
                texture.waitForReady(true);

                const Handle<Texture> textureHandle = CreateResource( texture, taskCounter );
                if (i == to_base(TextureSlot::UNIT0))
                {
                    albedoTexture = textureHandle;
                }

                tempMaterial->setTexture(static_cast<TextureSlot>(i),
                                         textureHandle,
                                         textureSampler,
                                         tex.operation());
                tempMaterial->setTextureUVMapping(static_cast<TextureSlot>(i), tex.uvSet(), tex.uvTransform());
            }
        }

        tempMaterial->captureImportedUVMappings();
        return tempMaterialHandle;
    }
} //namespace Divide
