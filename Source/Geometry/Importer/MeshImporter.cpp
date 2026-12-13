// Copyright (c) 2026 DIVIDE-Studio

#include "Headers/MeshImporter.h"
#include "Headers/DVDConverter.h"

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
    constexpr U16 ANIMATION_CACHE_VERSION = 1u;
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

    /// Smallest on-disk SubMeshData (empty name, empty LoD triangle lists, default material)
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
        if (animationCount == 0u)
        {
            return true;
        }
        const size_t minBytes = MinimumAnimationRecordBytes();
        return minBytes > 0u && animationCount <= payloadRemaining / minBytes;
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
    bool ImportData::saveToFile([[maybe_unused]] PlatformContext& context, const ResourcePath& path, const std::string_view fileName)
    {
        ByteBuffer tempBuffer;
        DIVIDE_ASSERT(_vertexBuffer != nullptr);
        tempBuffer << BYTE_BUFFER_VERSION;
        tempBuffer << _ID("BufferEntryPoint");
        tempBuffer << to_U32( _sourceFiles.size() );
        for ( const string& file : _sourceFiles )
        {
            tempBuffer << file;
        }
        tempBuffer << _sourceHash;
        tempBuffer << _modelName;
        tempBuffer << _modelPath;
        tempBuffer << _useDualQuatAnimation;
        tempBuffer << _animationCount;

        if (_vertexBuffer->serialize(tempBuffer))
        {
            tempBuffer << to_U32(_subMeshData.size());
            for (const SubMeshData& subMesh : _subMeshData)
            {
                if (!subMesh.serialize(tempBuffer))
                {
                    //handle error
                }
            }
            if (!_nodeData.serialize(tempBuffer))
            {
                //handle error
            }

            // Animations are handled by the SceneAnimator I/O
            return tempBuffer.dumpToFile(path, Util::StringFormat("{}.{}", fileName, g_parsedAssetGeometryExt));
        }

        return false;
    }

    bool ImportData::loadFromFile(PlatformContext& context, const ResourcePath& path, const std::string_view fileName)
    {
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

                U32 sourceFileCount = 0u;
                if (payloadRemaining( tempBuffer ) < sizeof( sourceFileCount ))
                {
                    return false;
                }
                tempBuffer >> sourceFileCount;
                // Each recorded path is at least a null terminator; reject counts that cannot fit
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

                Str<256> modelName{};
                ResourcePath modelPath{};
                bool useDualQuatAnimation = true;
                size_t animationCount = 0u;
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
                if (payloadRemaining( tempBuffer ) < sizeof( useDualQuatAnimation ) + sizeof( animationCount ))
                {
                    return false;
                }
                tempBuffer >> useDualQuatAnimation;
                tempBuffer >> animationCount;

                // Animations live in their own cache file. Without a matching one the model is imported again, geometry included
                ByteBuffer animationCache;
                if (animationCount > 0u)
                {
                    constexpr size_t animationHeaderBytes = sizeof( U16 ) + sizeof( U64 );
                    if (!animationCache.loadFromFile(path, Util::StringFormat( "{}.{}", fileName, g_parsedAssetAnimationExt )) ||
                        payloadRemaining( animationCache ) < animationHeaderBytes + 1u)
                    {
                        return false;
                    }
                    U16 animationVersion = 0u;
                    U64 animationHash = 0u;
                    animationCache >> animationVersion;
                    animationCache >> animationHash;
                    if (animationVersion != ANIMATION_CACHE_VERSION || animationHash != _sourceHash ||
                        payloadRemaining( animationCache ) == 0u)
                    {
                        return false;
                    }
                    // Reject before reserve/publish: a corrupt huge count with a tiny .DVDAnim must not allocate
                    if (!Import::detail::AnimationCountFitsRemainingPayload( animationCount, payloadRemaining( animationCache ) ))
                    {
                        return false;
                    }
                }

                // A cache that ends after its header (only the trailing format version byte is left) holds no geometry
                if (payloadRemaining( tempBuffer ) == 0u)
                {
                    return false;
                }

                // Publish members only after the caches validate, so a miss leaves ImportData clean for reimport
                _modelName = MOV( modelName );
                _modelPath = MOV( modelPath );
                _useDualQuatAnimation = useDualQuatAnimation;
                _animationCount = animationCount;
                _animationCache = MOV( animationCache );
                _animations.reserve(_animationCount);

                // The descriptor is updated from the input file but the name isn't, so that's all that we have to set here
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
                            //handle error
                            DIVIDE_UNEXPECTED_CALL();
                        }
                    }

                    if (!_nodeData.deserialize(tempBuffer))
                    {
                        //handle error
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
        dataOut << _name;
        dataOut << to_U32(_shadingMode);
        dataOut << to_U32(_bumpMethod);
        dataOut << baseColour();
        dataOut << emissive();
        dataOut << ambient();
        dataOut << specular();
        dataOut << specGloss();
        dataOut << CLAMPED_01(metallic());
        dataOut << CLAMPED_01(roughness());
        dataOut << CLAMPED_01(parallaxFactor());
        for (const TextureEntry& texture : _textures)
        {
            if (!texture.serialize(dataOut))
            {
                //handle error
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
        dataIn >> _name;
        dataIn >> temp; _shadingMode = static_cast<ShadingMode>(temp);
        dataIn >> temp; _bumpMethod = static_cast<BumpMethod>(temp);
        dataIn >> tempColourRGBA; baseColour(tempColourRGBA);
        dataIn >> tempColourRGB;  emissive(tempColourRGB);
        dataIn >> tempColourRGB;  ambient(tempColourRGB);
        dataIn >> tempColourRGBA; specular(tempColourRGBA);
        dataIn >> tempSG; specGloss(tempSG);
        dataIn >> temp2; metallic(temp2);
        dataIn >> temp2; roughness(temp2);
        dataIn >> temp2; parallaxFactor(temp2);
        for (TextureEntry& texture : _textures)
        {
            if (!texture.deserialize(dataIn))
            {
                //handle error
                DIVIDE_UNEXPECTED_CALL();
            }
        }

        return true;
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
        dataOut << to_U32(_operation);
        return true;
    }

    bool TextureEntry::deserialize(ByteBuffer& dataIn)
    {
        U32 data = 0u;
        dataIn >> _textureName;
        dataIn >> _texturePath;
        dataIn >> _srgb;
        dataIn >> _isNormalMap;
        dataIn >> _alphaForTransparency;
        dataIn >> data; _wrapU = static_cast<TextureWrap>(data);
        dataIn >> data; _wrapV = static_cast<TextureWrap>(data);
        dataIn >> data; _wrapW = static_cast<TextureWrap>(data);
        dataIn >> data; _operation = static_cast<TextureOperation>(data);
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
            const bool hashed = SourceIndex::ContentHash( SourceFilePath( _modelPath, file ), fileHash ) && fileHash != 0u;
            if ( textureDependency )
            {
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

    bool MeshImporter::loadMeshDataFromFile( PlatformContext& context, Import::ImportData& dataOut )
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
                Console::errorfn( "Failed to read mesh import settings '{}': missing or invalid version", settingsPath );
                return false;
            }
            if ( *version != 1u )
            {
                Console::errorfn( "Unsupported mesh import settings version: {}", settingsPath );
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
        }
        const std::string_view cacheName = dataOut._cacheName.empty() ? std::string_view{dataOut.modelName().c_str()}
                                                                    : std::string_view{dataOut._cacheName.c_str()};
        Time::ProfileTimer importTimer = {};
        importTimer.start();

        bool success = false;
        if (!context.config().debug.cache.enabled ||
            !context.config().debug.cache.geometry ||
            !dataOut.loadFromFile( context, Paths::g_geometryCacheLocation, cacheName ) )
        {
            Console::printfn(LOCALE_STR("MESH_NOT_LOADED_FROM_FILE"), dataOut.modelName());

            if (DVDConverter::Load(context, dataOut))
            {
                // _sourceHash is the Assimp snapshot hash from Load; do not rehash the files (they may have changed)
                if ( dataOut._sourceHash == 0u || dataOut._sourceFiles.empty() )
                {
                    Console::errorfn( "Source files of mesh '{}' cannot be hashed. The geometry cache will not be written", dataOut.modelName() );
                    dataOut._sourceHash = 0u;
                }
                else if (dataOut.saveToFile(context, Paths::g_geometryCacheLocation, cacheName))
                {
                    Console::printfn(LOCALE_STR("MESH_SAVED_TO_FILE"), dataOut.modelName());
                }
                else
                {
                    Console::printfn(LOCALE_STR("MESH_NOT_SAVED_TO_FILE"), dataOut.modelName());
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

    bool MeshImporter::loadMesh( PlatformContext& context, ResourcePtr<Mesh> mesh )
    {
        Time::ProfileTimer importTimer;
 
        importTimer.start();
        Import::ImportData tempMeshData( mesh->assetLocation(), mesh->assetName() );
        if (!MeshImporter::loadMeshDataFromFile( context, tempMeshData ))
        {
            return false;
        }

        const AttributeMap attributes = tempMeshData._vertexBuffer->generateAttributeMap();

        Attorney::MeshImporter::geometryBuffer(*mesh, tempMeshData._vertexBuffer);
        DIVIDE_ASSERT(mesh->geometryBuffer() != nullptr && tempMeshData._vertexBuffer == nullptr);

        mesh->renderState().drawState(true);
        mesh->setAnimationCount(tempMeshData._animationCount, tempMeshData._useDualQuatAnimation);
        std::atomic_uint taskCounter(0u);

        for (const Import::SubMeshData& subMeshData : tempMeshData._subMeshData)
        {
            const size_t boneCount = tempMeshData._animationCount > 0u ? subMeshData._boneCount : 0u;
            const SkinningMode skinningMode = boneCount == 0u
                                                         ? SkinningMode::COUNT
                                                         : tempMeshData._useDualQuatAnimation 
                                                                            ? SkinningMode::DUAL_QUAT
                                                                            : SkinningMode::MATRIX;
            
            // Submesh is created as a resource when added to the SceneGraph
            ResourceDescriptor<SubMesh> subMeshDescriptor( subMeshData.name().c_str() );
            subMeshDescriptor.data(
            { 
                boneCount,
                subMeshData._index, 
                0u
            });

            Handle<SubMesh> tempSubMeshHandle = CreateResource(subMeshDescriptor );

            SubMesh* tempSubMesh = Get(tempSubMeshHandle);
            // it may already be loaded
            if (!tempSubMesh->parentMesh())
            {
                Attorney::MeshImporter::addSubMesh(*mesh, tempSubMeshHandle, subMeshData._index);
                Attorney::SubMeshMesh::setParentMesh( *tempSubMesh, mesh );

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
                    tempSubMesh->setMaterialTemplate(loadSubMeshMaterial(subMeshData._material, tempMeshData.fromFile(), skinningMode, taskCounter), attributes );
                }
            }
        }

        Attorney::MeshImporter::setNodeData(*mesh, tempMeshData._nodeData);

        if ( tempMeshData._animationCount > 0u )
        {
            SceneAnimator* animator = mesh->getAnimator();
            DIVIDE_ASSERT(animator != nullptr);

            ByteBuffer tempBuffer;

            const string saveFileName = Util::StringFormat( "{}.{}", tempMeshData._cacheName.empty()
                ? tempMeshData.modelName().c_str() : tempMeshData._cacheName.c_str(), g_parsedAssetAnimationExt );
            if (tempMeshData.loadedFromFile())
            {
                animator->load(context, tempMeshData._animationCache);
            }
            else
            {
                // We lose ownership of animations here ...
                Attorney::SceneAnimatorMeshImporter::registerAnimations(*animator, tempMeshData._animations);
                DIVIDE_ASSERT(tempMeshData._animations.empty());

                DIVIDE_EXPECTED_CALL( animator->init(context, MOV(tempMeshData._skeleton)) );

                tempBuffer << ANIMATION_CACHE_VERSION;
                tempBuffer << tempMeshData._sourceHash;
                animator->save(context, tempBuffer);
                if (!tempBuffer.dumpToFile(Paths::g_geometryCacheLocation, saveFileName ))
                {
                    Console::errorfn(LOCALE_STR("MESH_NOT_SAVED_TO_FILE"), tempMeshData.modelName());
                }
            }
        }

        WAIT_FOR_CONDITION(taskCounter.load() == 0);

        importTimer.stop();
        Console::d_printfn(LOCALE_STR("PARSE_MESH_TIME"),
                           tempMeshData.modelName(),
                           Time::MicrosecondsToMilliseconds<F32>(importTimer.get()));

        return true;
    }

    /// Load the material for the current SubMesh
    Handle<Material> MeshImporter::loadSubMeshMaterial( const Import::MaterialData& importData, const bool loadedFromCache, const SkinningMode skinningMode, std::atomic_uint& taskCounter)
    {
        bool wasInCache = false;
        Handle<Material> tempMaterialHandle = CreateResource(ResourceDescriptor<Material>(importData.name().c_str()), wasInCache);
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
        tempMaterial->properties().specular(importData.specular().rgb);
        tempMaterial->properties().shininess(importData.specular().a);
        tempMaterial->properties().specGloss(importData.specGloss());
        tempMaterial->properties().metallic(importData.metallic());
        tempMaterial->properties().roughness(importData.roughness());
        tempMaterial->properties().parallaxFactor(importData.parallaxFactor());

        tempMaterial->properties().baseColour(importData.baseColour());
        tempMaterial->properties().ignoreTexDiffuseAlpha(importData.ignoreTexDiffuseAlpha());
        tempMaterial->properties().shadingMode(importData.shadingMode());
        tempMaterial->properties().bumpMethod(importData.bumpMethod());
        tempMaterial->properties().doubleSided(importData.doubleSided());

        SamplerDescriptor textureSampler = {};

        TextureDescriptor textureDescriptor
        {
            ._texType = TextureType::TEXTURE_2D_ARRAY
        };

        for (U32 i = 0; i < to_base(TextureSlot::COUNT); ++i)
        {
            const Import::TextureEntry& tex = importData._textures[i];
            if (!tex.textureName().empty())
            {
                textureSampler._wrapU = tex.wrapU();
                textureSampler._wrapV = tex.wrapV();
                textureSampler._wrapW = tex.wrapW();

                textureDescriptor._packing = tex.srgb() ? GFXImagePacking::NORMALIZED_SRGB
                                                      : GFXImagePacking::NORMALIZED;

                textureDescriptor._textureOptions._isNormalMap = tex.isNormalMap();
                textureDescriptor._textureOptions._alphaChannelTransparency = tex.alphaForTransparency();

                ResourceDescriptor<Texture> texture(tex.textureName(), textureDescriptor );
                texture.assetName(tex.textureName());
                texture.assetLocation(tex.texturePath());
                // No need to fire off additional threads just to wait on the result immediately after
                texture.waitForReady(true);

                tempMaterial->setTexture(static_cast<TextureSlot>(i),
                                         CreateResource( texture, taskCounter ),
                                         textureSampler,
                                         tex.operation());
            }
        }

        return tempMaterialHandle;
    }
} //namespace Divide
