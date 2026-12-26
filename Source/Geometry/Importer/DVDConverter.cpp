// Copyright (c) 2026 DIVIDE-Studio
#include "Headers/DVDConverter.h"
#include "Headers/CardLoD.h"
#include "Headers/MeshImporter.h"

#include "Core/Headers/PlatformContext.h"
#include "Core/Headers/RenderSmokeTest.h"
#include "Geometry/Animations/Headers/AnimationUtils.h"
#include "Geometry/Animations/Headers/SceneAnimator.h"
#include "Geometry/Animations/Headers/Skeleton.h"
#include "Geometry/Material/Headers/LegacyMaterialConversion.h"
#include "Geometry/Shapes/Headers/SubMesh.h"
#include "Platform/File/Headers/FileManagement.h"
#include "Platform/Video/Buffers/VertexBuffer/Headers/VertexBuffer.h"
#include "Platform/Video/Headers/GFXDevice.h"
#include "Utility/Headers/ImageTools.h"
#include "Utility/Headers/Localization.h"
#include "Utility/Headers/SourceIndex.h"

#include <assimp/DefaultIOSystem.h>
#include <assimp/DefaultLogger.hpp>
#include <assimp/Importer.hpp>
#include <assimp/IOStream.hpp>
#include <assimp/IOSystem.hpp>
#include <assimp/Logger.hpp>
#include <assimp/LogStream.hpp>
#include <assimp/GltfMaterial.h>
#include <assimp/postprocess.h>
#include <assimp/scene.h>
#include <assimp/types.h>

#include <meshoptimizer.h>

#if defined(ENABLE_UNIT_TESTING)
static Divide::string g_dvdPostImportReopenNeedle{};
static Divide::DVDConverter::TestHooks::DiskRewrite g_dvdPostImportReopenRewrite{};
static bool g_dvdPostImportReopenArmed{ false };
#endif

namespace Divide {

namespace {
    // Meshes with fewer than g_minIndexCountForAutoLoD indices will skip auto-LoD generation
    constexpr size_t g_minIndexCountForAutoLoD = 4096;

    struct AssimpStream final : Assimp::LogStream
    {
        void write(const char* message) override
        {
            Console::printfn("{}", message);
        }
    };

    constexpr U32 g_severity = Config::Build::IS_DEBUG_BUILD ? Assimp::Logger::VERBOSE : Assimp::Logger::NORMAL;

    constexpr bool g_removeLinesAndPoints = true;

    struct vertexWeight 
    {
        U8 _boneID = Bone::INVALID_BONE_IDX;
        F32 _boneWeight = 0.f;
    };

    /// Recursively creates an internal node structure matching the current scene and animation.
    Bone* CreateBoneTree(aiNode* pNode, Bone* parent)
    {
        // set the parent; in case this is the root node, it will be null
        Bone* internalNode = new Bone(pNode->mName.data, parent);

        AnimUtils::TransformMatrix(pNode->mTransformation, internalNode->_localTransform);

        for (U32 i = 0u; i < pNode->mNumChildren; ++i)
        {
            CreateBoneTree(pNode->mChildren[i], internalNode);
        }

        return internalNode;
    }

    constexpr std::string_view g_textureDependencyPrefix = "tex:";

    /// Records a dependency whose absence is a valid input (texture probes, an OBJ's missing material library).
    /// Repeat lookups of one path that disagree leave the import uncacheable.
    void RecordOptionalDependency( Import::ImportData& data, const ResourcePath& path, const bool present, const U64* knownHash = nullptr )
    {
        U64 observedHash = 0u;
        if ( present )
        {
            if ( knownHash != nullptr )
            {
                observedHash = *knownHash;
            }
            else if ( !SourceIndex::ContentHash( path, observedHash ) )
            {
                observedHash = 0u;
            }
            if ( observedHash == 0u )
            {
                data._sourceHash = 0u;
            }
        }

        // One separator style, so the same file reached through differently built paths is one entry
        const string entry = string{ g_textureDependencyPrefix } + path.fileSystemPath().generic_string().c_str();
        const auto existing = eastl::find( data._sourceFiles.begin(), data._sourceFiles.end(), entry );
        if ( existing != data._sourceFiles.end() )
        {
            const size_t index = to_size( eastl::distance( data._sourceFiles.begin(), existing ) );
            if ( index >= data._sourceFileHashes.size() || data._sourceFileHashes[index] != observedHash )
            {
                data._sourceHash = 0u;
            }
            return;
        }

        data._sourceFiles.push_back( entry );
        data._sourceFileHashes.push_back( observedHash );
        // Never seed a zero Assimp snapshot hash from optional deps (preserves open-mismatch invalidate)
        if ( data._sourceHash != 0u )
        {
            data._sourceHash = (data._sourceHash ^ _ID( entry.c_str() ) ^ observedHash) * prime_64_const;
        }
    }
}; //namespace 

namespace DVDConverter
{
bool NormalizeScene( const aiScene& scene, const float3& rotationDegrees, const F32 scale )
{
    if ( !std::isfinite( scale ) || scale <= 0.f )
    {
        Console::errorfn( "Mesh import normalization requires a finite positive scale." );
        return false;
    }
    for ( U8 axis = 0u; axis < 3u; ++axis )
    {
        if ( !std::isfinite( rotationDegrees[axis] ) ||
             std::abs( std::remainder( rotationDegrees[axis], 90.f ) ) > 0.0001f )
        {
            Console::errorfn( "Mesh import axis corrections must be finite multiples of 90 degrees." );
            return false;
        }
    }

    aiMatrix4x4 rx, ry, rz;
    aiMatrix4x4::RotationX( Angle::to_RADIANS( Angle::DEGREES_F{rotationDegrees.x} ), rx );
    aiMatrix4x4::RotationY( Angle::to_RADIANS( Angle::DEGREES_F{rotationDegrees.y} ), ry );
    aiMatrix4x4::RotationZ( Angle::to_RADIANS( Angle::DEGREES_F{rotationDegrees.z} ), rz );
    const aiMatrix3x3 rotation{ rz * ry * rx };
    const aiQuaternion orientation{ rotation };
    aiQuaternion inverseOrientation = orientation;
    inverseOrientation.Conjugate();
    aiMatrix4x4 basis{ rotation };
    basis.a1 *= scale; basis.a2 *= scale; basis.a3 *= scale;
    basis.b1 *= scale; basis.b2 *= scale; basis.b3 *= scale;
    basis.c1 *= scale; basis.c2 *= scale; basis.c3 *= scale;
    aiMatrix4x4 inverseBasis = basis;
    inverseBasis.Inverse();

    const auto normalizeNodes = [&]( const auto& self, aiNode* node ) -> void
    {
        if ( node == nullptr )
        {
            return;
        }
        node->mTransformation = basis * node->mTransformation * inverseBasis;
        for ( U32 i = 0u; i < node->mNumChildren; ++i )
        {
            self( self, node->mChildren[i] );
        }
    };
    normalizeNodes( normalizeNodes, scene.mRootNode );
    const auto normalizeVertices = [&]( auto& mesh )
    {
        for ( U32 v = 0u; v < mesh.mNumVertices; ++v )
        {
            if ( mesh.mVertices != nullptr ) mesh.mVertices[v] = basis * mesh.mVertices[v];
            if ( mesh.mNormals != nullptr ) mesh.mNormals[v] = rotation * mesh.mNormals[v];
            if ( mesh.mTangents != nullptr ) mesh.mTangents[v] = rotation * mesh.mTangents[v];
            if ( mesh.mBitangents != nullptr ) mesh.mBitangents[v] = rotation * mesh.mBitangents[v];
        }
    };
    for ( U32 i = 0u; i < scene.mNumMeshes; ++i )
    {
        aiMesh& mesh = *scene.mMeshes[i];
        normalizeVertices( mesh );
        for ( U32 j = 0u; j < mesh.mNumAnimMeshes; ++j )
        {
            normalizeVertices( *mesh.mAnimMeshes[j] );
        }
        for ( U32 j = 0u; j < mesh.mNumBones; ++j )
        {
            auto& offset = mesh.mBones[j]->mOffsetMatrix;
            offset = basis * offset * inverseBasis;
        }
        if ( mesh.mNumVertices > 0u )
        {
            mesh.mAABB.mMin = mesh.mAABB.mMax = mesh.mVertices[0u];
            for ( U32 v = 1u; v < mesh.mNumVertices; ++v )
            {
                for ( U8 axis = 0u; axis < 3u; ++axis )
                {
                    mesh.mAABB.mMin[axis] = std::min( mesh.mAABB.mMin[axis], mesh.mVertices[v][axis] );
                    mesh.mAABB.mMax[axis] = std::max( mesh.mAABB.mMax[axis], mesh.mVertices[v][axis] );
                }
            }
        }
    }
    for ( U32 i = 0u; i < scene.mNumAnimations; ++i )
    {
        aiAnimation& animation = *scene.mAnimations[i];
        for ( U32 j = 0u; j < animation.mNumChannels; ++j )
        {
            aiNodeAnim& channel = *animation.mChannels[j];
            for ( U32 k = 0u; k < channel.mNumPositionKeys; ++k )
            {
                channel.mPositionKeys[k].mValue = basis * channel.mPositionKeys[k].mValue;
            }
            for ( U32 k = 0u; k < channel.mNumRotationKeys; ++k )
            {
                auto& value = channel.mRotationKeys[k].mValue;
                value = orientation * value * inverseOrientation;
                value.Normalize();
            }
            for ( U32 k = 0u; k < channel.mNumScalingKeys; ++k )
            {
                auto& value = channel.mScalingKeys[k].mValue;
                // Axis permutations preserve diagonal scale, unlike arbitrary rotations.
                value = { std::abs( rotation.a1 ) * value.x + std::abs( rotation.a2 ) * value.y + std::abs( rotation.a3 ) * value.z,
                          std::abs( rotation.b1 ) * value.x + std::abs( rotation.b2 ) * value.y + std::abs( rotation.b3 ) * value.z,
                          std::abs( rotation.c1 ) * value.x + std::abs( rotation.c2 ) * value.y + std::abs( rotation.c3 ) * value.z };
            }
        }
    }
    return true;
}

namespace detail
{
    // Converted to metallic-roughness (decision 0013)
    constexpr std::array<I32, 7> LEGACY_SHADING_MODELS{
        aiShadingMode_Gouraud, aiShadingMode_Phong, aiShadingMode_Blinn, aiShadingMode_OrenNayar,
        aiShadingMode_Minnaert, aiShadingMode_CookTorrance, aiShadingMode_Fresnel
    };

    static hashMap<U32, ShadingMode> fillShadingModeMap()
    {
        hashMap<U32, ShadingMode> shadingMap;
        shadingMap[aiShadingMode_PBR_BRDF] = ShadingMode::PBR_MR;
        shadingMap[aiShadingMode_NoShading] = ShadingMode::FLAT;
        shadingMap[aiShadingMode_Toon] = ShadingMode::TOON;
        shadingMap[aiShadingMode_Flat] = ShadingMode::FLAT;
        for (const I32 legacyModel : LEGACY_SHADING_MODELS)
        {
            shadingMap[to_U32(legacyModel)] = ShadingMode::PBR_MR;
        }
        return shadingMap;
    }

    static hashMap<U32, TextureOperation> fillTextureOperationMap()
    {
        hashMap<U32, TextureOperation> operationMap;
        operationMap[aiTextureOp_Multiply] = TextureOperation::MULTIPLY;
        operationMap[aiTextureOp_Add] = TextureOperation::ADD;
        operationMap[aiTextureOp_Subtract] = TextureOperation::SUBTRACT;
        operationMap[aiTextureOp_Divide] = TextureOperation::DIVIDE;
        operationMap[aiTextureOp_SmoothAdd] = TextureOperation::SMOOTH_ADD;
        operationMap[aiTextureOp_SignedAdd] = TextureOperation::SIGNED_ADD;
        operationMap[/*aiTextureOp_Replace*/ 7] = TextureOperation::REPLACE;
        return operationMap;
    }

    NO_DESTROY static hashMap<U32, ShadingMode> aiShadingModeInternalTable = fillShadingModeMap();

    bool IsLegacyShadingModel(const I32 shadingModel) noexcept
    {
        return std::ranges::find(LEGACY_SHADING_MODELS, shadingModel) != LEGACY_SHADING_MODELS.cend();
    }

    bool AssimpShadingMode(const I32 shadingModel, ShadingMode& shadingModeOut) noexcept
    {
        const auto it = aiShadingModeInternalTable.find(to_U32(shadingModel));
        if (it == aiShadingModeInternalTable.cend())
        {
            return false;
        }

        shadingModeOut = it->second;
        return true;
    }
    NO_DESTROY static hashMap<U32, TextureOperation> aiTextureOperationTable = fillTextureOperationMap();

    [[nodiscard]] TextureOperation AssimpTextureOperation(const aiTextureOp operation)
    {
        const auto it = aiTextureOperationTable.find(to_U32(operation));
        return it == aiTextureOperationTable.cend() ? TextureOperation::NONE : it->second;
    }
}; //namespace detail

void OnStartup([[maybe_unused]] const PlatformContext& context)
{
    Assimp::DefaultLogger::create("", Assimp::Logger::VERBOSE);
    Assimp::DefaultLogger::get()->attachStream(new AssimpStream(), g_severity);
}

void OnShutdown()
{
    Assimp::DefaultLogger::kill();
}

detail::BoneBindingStatus detail::RegisterBoneBinding( Bone& bone, const mat4<F32>& offset,
                                                        U16& nextBoneIndex ) noexcept
{
    if ( bone._boneID == Bone::INVALID_BONE_IDX )
    {
        if ( nextBoneIndex >= Config::MAX_BONE_COUNT_PER_NODE || nextBoneIndex >= Bone::INVALID_BONE_IDX )
        {
            return BoneBindingStatus::LIMIT_EXCEEDED;
        }

        bone._offsetMatrix = offset;
        bone._boneID = to_U8( nextBoneIndex++ );
        return BoneBindingStatus::REGISTERED;
    }

    constexpr F32 offsetTolerance = 0.0001f;
    return bone._offsetMatrix.compare( offset, offsetTolerance ) ? BoneBindingStatus::REUSED
                                                                 : BoneBindingStatus::CONFLICT;
}

bool detail::BindPoseNeedsMatrixSkinning( const Bone& bone, const mat4<F32>& parentTransform ) noexcept
{
    constexpr F32 scaleTolerance = 1e-3f;

    const mat4<F32> modelTransform = bone._localTransform * parentTransform;
    if ( bone._boneID != Bone::INVALID_BONE_IDX )
    {
        Animation::JointTransform skin;
        if ( !Animation::DecomposeJointMatrix( bone._offsetMatrix * modelTransform, skin ) || !skin._scale.compare( VECTOR3_UNIT, scaleTolerance ) )
        {
            return true;
        }
    }

    for ( const Bone_uptr& child : bone.children() )
    {
        if ( BindPoseNeedsMatrixSkinning( *child, modelTransform ) )
        {
            return true;
        }
    }

    return false;
}

/// Serves Assimp a frozen byte snapshot so the recorded content hash matches the imported geometry
class SnapshotIOStream final : public Assimp::IOStream
{
public:
    explicit SnapshotIOStream( vector<U8> bytes )
        : _bytes( MOV( bytes ) )
    {
    }

    size_t Read( void* pvBuffer, size_t pSize, size_t pCount ) override
    {
        if ( pSize == 0u || pCount == 0u )
        {
            return 0u;
        }
        const size_t want = pSize * pCount;
        const size_t have = _bytes.size() - _pos;
        const size_t n = std::min( want, have );
        if ( n > 0u )
        {
            std::memcpy( pvBuffer, _bytes.data() + _pos, n );
            _pos += n;
        }
        return n / pSize;
    }

    size_t Write( const void*, size_t, size_t ) override
    {
        return 0u;
    }

    aiReturn Seek( size_t pOffset, aiOrigin pOrigin ) override
    {
        size_t next = _pos;
        switch ( pOrigin )
        {
            case aiOrigin_SET: next = pOffset; break;
            case aiOrigin_CUR: next = _pos + pOffset; break;
            case aiOrigin_END: next = _bytes.size() + pOffset; break;
            default: return aiReturn_FAILURE;
        }
        if ( next > _bytes.size() )
        {
            return aiReturn_FAILURE;
        }
        _pos = next;
        return aiReturn_SUCCESS;
    }

    size_t Tell() const override
    {
        return _pos;
    }

    size_t FileSize() const override
    {
        return _bytes.size();
    }

    void Flush() override
    {
    }

private:
    vector<U8> _bytes;
    size_t _pos{ 0u };
};

class RecordingIOSystem final : public Assimp::IOSystem
{
public:
    explicit RecordingIOSystem( const ResourcePath& modelDirectory )
        : _modelDirectory( modelDirectory.fileSystemPath() )
    {
    }

    bool Exists( const char* file ) const override
    {
        return _system.Exists( file );
    }

    char getOsSeparator() const override
    {
        return _system.getOsSeparator();
    }

    void Close( Assimp::IOStream* stream ) override
    {
        if ( stream == nullptr )
        {
            return;
        }
        if ( dynamic_cast<SnapshotIOStream*>( stream ) != nullptr )
        {
            delete stream;
            return;
        }
        _system.Close( stream );
    }

    Assimp::IOStream* Open( const char* file, const char* mode = "rb" ) override
    {
        if ( mode == nullptr || mode[0] != 'r' )
        {
            return _system.Open( file, mode );
        }

        const ResourcePath absolute{ file };
        std::filesystem::path parent = absolute.fileSystemPath().parent_path();
        if ( parent.empty() )
        {
            parent = ".";
        }
        const ResourcePath directory{ parent.generic_string() };
        const string name{ absolute.fileSystemPath().filename().string().c_str() };

        // Measure and read through one handle, so a file that grows or shrinks in between never yields a prefix
        std::ifstream stream;
        if ( readFile( directory, name, FileType::BINARY, stream ) != FileError::NONE )
        {
            recordFailedOpen( file, absolute );
            return nullptr;
        }
        stream.seekg( 0, std::ios::end );
        const std::streamoff size = stream.tellg();
        if ( size < 0 )
        {
            recordFailedOpen( file, absolute );
            return nullptr;
        }
        stream.seekg( 0, std::ios::beg );

        vector<U8> bytes( to_size( size ) );
        if ( !bytes.empty() )
        {
            stream.read( reinterpret_cast<char*>( bytes.data() ), static_cast<std::streamsize>( bytes.size() ) );
            if ( to_size( stream.gcount() ) != bytes.size() )
            {
                recordFailedOpen( file, absolute );
                return nullptr;
            }
        }

        if ( eastl::find( _misses.begin(), _misses.end(), absolute ) != _misses.end() )
        {
            // Missing earlier in this import and present now: no single cache key describes it
            _conflict = true;
        }
        recordOpen( file, SourceIndex::HashBytes( bytes.data(), bytes.size() ) );
        return new SnapshotIOStream( MOV( bytes ) );
    }

    [[nodiscard]] vector<string>& files() noexcept { return _files; }
    [[nodiscard]] vector<U64>& hashes() noexcept { return _hashes; }
    /// Files Assimp tried to open that did not exist, such as an OBJ's absent material library
    [[nodiscard]] const vector<ResourcePath>& misses() const noexcept { return _misses; }

    [[nodiscard]] U64 combinedHash() const noexcept
    {
        if ( _conflict )
        {
            return 0u;
        }
        U64 combined = 0u;
        for ( const U64 fileHash : _hashes )
        {
            if ( fileHash == 0u )
            {
                return 0u;
            }
            combined = combined == 0u ? fileHash : (combined ^ fileHash) * prime_64_const;
        }
        return combined;
    }

private:
    void recordOpen( const char* file, const U64 contentHash )
    {
        // Keep the path as Assimp built it: collapsing ".." would skip a symlinked folder that the open followed
        const std::filesystem::path opened{ file };
        std::filesystem::path relative = opened.lexically_relative( _modelDirectory );
        if ( relative.empty() )
        {
            relative = opened;
        }

        const string entry{ relative.generic_string().c_str() };
        const auto existing = eastl::find( _files.begin(), _files.end(), entry );
        if ( existing == _files.end() )
        {
            _files.push_back( entry );
            _hashes.push_back( contentHash );
        }
        else
        {
            // A later Assimp open of the same path can see different bytes; keep only a matching hash
            const size_t index = to_size( eastl::distance( _files.begin(), existing ) );
            if ( _hashes[index] != contentHash )
            {
                _hashes[index] = 0u;
            }
        }
    }

    void recordFailedOpen( const char* file, const ResourcePath& absolute )
    {
        if ( fileExists( absolute ) )
        {
            // Present but unreadable: a zero hash keeps this import out of the cache
            recordOpen( file, 0u );
            return;
        }
        if ( eastl::find( _misses.begin(), _misses.end(), absolute ) == _misses.end() )
        {
            _misses.push_back( absolute );
        }
    }

    Assimp::DefaultIOSystem _system;
    std::filesystem::path _modelDirectory;
    vector<string> _files;
    vector<U64> _hashes;
    vector<ResourcePath> _misses;
    bool _conflict{ false };
};

#if defined(ENABLE_UNIT_TESTING)
namespace TestHooks
{
    void SetPostImportReopenRewrite( string pathNeedle, DiskRewrite rewrite )
    {
        g_dvdPostImportReopenNeedle = MOV( pathNeedle );
        g_dvdPostImportReopenRewrite = MOV( rewrite );
        g_dvdPostImportReopenArmed = !g_dvdPostImportReopenNeedle.empty() && static_cast<bool>( g_dvdPostImportReopenRewrite );
    }

    void ClearPostImportReopenRewrite() noexcept
    {
        g_dvdPostImportReopenNeedle.clear();
        g_dvdPostImportReopenRewrite = {};
        g_dvdPostImportReopenArmed = false;
    }

    U64 HashAfterForcedReopen( const ResourcePath& modelDirectory,
                               const char* relativeFile,
                               DiskRewrite rewrite,
                               vector<string>& filesOut )
    {
        RecordingIOSystem io( modelDirectory );
        const string path = (modelDirectory / relativeFile).string();
        Assimp::IOStream* first = io.Open( path.c_str(), "rb" );
        if ( first != nullptr )
        {
            io.Close( first );
        }
        if ( rewrite )
        {
            rewrite();
        }
        Assimp::IOStream* second = io.Open( path.c_str(), "rb" );
        if ( second != nullptr )
        {
            io.Close( second );
        }
        filesOut = io.files();
        return io.combinedHash();
    }
}
#endif

U32 PopulateNodeData(aiNode* node, MeshNodeData& target, const aiMatrix4x4& axisCorrectionBasis)
{
    if (node == nullptr)
    {
        return 0u;
    }

    AnimUtils::TransformMatrix(axisCorrectionBasis * node->mTransformation, target._transform);

    target._name = node->mName.C_Str();
    target._meshIndices.resize(node->mNumMeshes);
    for (U32 i = 0u; i < node->mNumMeshes; ++i)
    {
        target._meshIndices[i] = node->mMeshes[i];
    }

    U32 numChildren = 0u;
    target._children.resize(node->mNumChildren);
    for (U32 i = 0u; i < node->mNumChildren; ++i)
    {
        numChildren += PopulateNodeData(node->mChildren[i], target._children[i], aiMatrix4x4{} );
    }

    return numChildren + node->mNumChildren;
}

U32 ConfigureImporter(Assimp::Importer& importer)
{
    importer.SetPropertyInteger(AI_CONFIG_PP_SBP_REMOVE, g_removeLinesAndPoints ? aiPrimitiveType_LINE | aiPrimitiveType_POINT : 0);
    importer.SetPropertyInteger(AI_CONFIG_PP_FD_REMOVE, 1);
    // The area test would drop every triangle of a small, dense mesh: only triangles that repeat a vertex are degenerate.
    importer.SetPropertyBool(AI_CONFIG_PP_FD_CHECKAREA, false);
    importer.SetPropertyInteger(AI_CONFIG_IMPORT_TER_MAKE_UVS, 1);
    importer.SetPropertyInteger(AI_CONFIG_GLOB_MEASURE_TIME, 1);
    importer.SetPropertyInteger(AI_CONFIG_PP_LBW_MAX_WEIGHTS, 4);
    importer.SetPropertyFloat(AI_CONFIG_PP_GSN_MAX_SMOOTHING_ANGLE, 80.0f);

    constexpr auto assimpFlag = []( const aiPostProcessSteps step ) noexcept -> U32
    {
        return static_cast<U32>( step );
    };

    // GenBoundingBoxes sets bit 31, so convert each flag before combining to avoid a signed mask on MSVC.
    constexpr U32 ppSteps = assimpFlag( aiProcess_GlobalScale ) |
                            assimpFlag( aiProcess_JoinIdenticalVertices ) |
                            assimpFlag( aiProcess_LimitBoneWeights ) |
                            assimpFlag( aiProcess_RemoveRedundantMaterials ) |
                            // aiProcess_FixInfacingNormals is left out: it breaks back faces inside the Sponza Atrium model
                            assimpFlag( aiProcess_SplitLargeMeshes ) |
                            assimpFlag( aiProcess_FindInstances ) |
                            assimpFlag( aiProcess_Triangulate ) |
                            assimpFlag( aiProcess_GenUVCoords ) |
                            assimpFlag( aiProcess_SortByPType ) |
                            assimpFlag( aiProcess_FindDegenerates ) |
                            assimpFlag( aiProcess_FindInvalidData ) |
                            ( Config::Build::IS_DEBUG_BUILD ? assimpFlag( aiProcess_ValidateDataStructure ) : 0u ) |
                            assimpFlag( aiProcess_OptimizeMeshes ) |
                            assimpFlag( aiProcess_GenBoundingBoxes );
                            // No aiProcess_CalcTangentSpace: missing tangents are generated from the normal map's UV set
                            // in LoadSubMeshGeometry so a normalTexture.texCoord of 1 does not light in the UV0 frame.
                            // Authored tangents are kept as Assimp left them.
                            // No aiProcess_TransformUVCoords: each texture keeps its own UV transform (see LoadSubMeshMaterial).
                            // The step bakes one UV channel per distinct transform, drops positive glTF rotations and applies glTF offsets in the wrong order.

    return ppSteps;
}

bool Load(PlatformContext& context, Import::ImportData& target)
{
    const ResourcePath& filePath = target.modelPath();
    const Str<256>& fileName = target.modelName();

    Assimp::Importer importer;
    auto recordingIO = std::make_unique<RecordingIOSystem>( filePath );
    RecordingIOSystem* recorder = recordingIO.get();
    importer.SetIOHandler( recordingIO.release() );
    const U32 ppSteps = ConfigureImporter(importer);

    const string modelPath = (filePath / fileName).string();
    // The file is read first and processed second: how missing normals are generated depends on what the file holds.
    const aiScene* aiScenePointer = importer.ReadFile( modelPath.c_str(), 0u );
#if defined(ENABLE_UNIT_TESTING)
    if ( g_dvdPostImportReopenArmed )
    {
        g_dvdPostImportReopenArmed = false;
        TestHooks::DiskRewrite rewrite = MOV( g_dvdPostImportReopenRewrite );
        g_dvdPostImportReopenRewrite = {};
        const string needle = MOV( g_dvdPostImportReopenNeedle );
        g_dvdPostImportReopenNeedle.clear();
        string reopenPath = modelPath;
        for ( const string& recorded : recorder->files() )
        {
            if ( recorded.find( needle ) != string::npos )
            {
                reopenPath = (filePath / recorded).string();
                break;
            }
        }
        if ( rewrite )
        {
            rewrite();
        }
        Assimp::IOStream* again = recorder->Open( reopenPath.c_str(), "rb" );
        if ( again != nullptr )
        {
            recorder->Close( again );
        }
    }
#endif
    target._sourceHash = recorder->combinedHash();
    target._sourceFiles = MOV( recorder->files() );
    target._sourceFileHashes = MOV( recorder->hashes() );
    for ( const ResourcePath& missed : recorder->misses() )
    {
        // Creating the missing file later (an OBJ's authored material library) must invalidate the cache
        RecordOptionalDependency( target, missed, false );
    }

    if (!aiScenePointer)
    {
        Console::errorfn(LOCALE_STR("ERROR_IMPORTER_FILE"), fileName, importer.GetErrorString());
        return false;
    }

    const bool isGLTF = hasExtension(fileName.c_str(), "gltf") || hasExtension(fileName.c_str(), "glb");
    const U32 normalStep = detail::UseFlatNormals( *aiScenePointer, isGLTF ) ? to_U32(aiProcess_GenNormals) : to_U32(aiProcess_GenSmoothNormals);
    aiScenePointer = importer.ApplyPostProcessing( ppSteps | normalStep );

    if (!aiScenePointer)
    {
        Console::errorfn(LOCALE_STR("ERROR_IMPORTER_FILE"), fileName, importer.GetErrorString());
        return false;
    }

    if ( !target._cacheName.empty() &&
         !NormalizeScene( *aiScenePointer, target._importRotationDegrees, target._importScale ) )
    {
        return false;
    }

    aiMatrix4x4 axisCorrectionBasis;
    if (aiScenePointer->mMetaData)
    {
        I32 UpAxis = 1, UpAxisSign = 1, FrontAxis = 2, FrontAxisSign = 1, CoordAxis = 0, CoordAxisSign = 1;
        D64 UnitScaleFactor = 1.0;
        aiScenePointer->mMetaData->Get<int>("UpAxis", UpAxis);
        aiScenePointer->mMetaData->Get<int>("UpAxisSign", UpAxisSign);
        aiScenePointer->mMetaData->Get<int>("FrontAxis", FrontAxis);
        aiScenePointer->mMetaData->Get<int>("FrontAxisSign", FrontAxisSign);
        aiScenePointer->mMetaData->Get<int>("CoordAxis", CoordAxis);
        aiScenePointer->mMetaData->Get<int>("CoordAxisSign", CoordAxisSign);
        aiScenePointer->mMetaData->Get<D64>("UnitScaleFactor", UnitScaleFactor);

        aiVector3D upVec, forwardVec, rightVec;
        upVec[to_U32(UpAxis)]         = to_F32(UpAxisSign    * UnitScaleFactor);
        forwardVec[to_U32(FrontAxis)] = to_F32(FrontAxisSign * UnitScaleFactor);
        rightVec[to_U32(CoordAxis)]   = to_F32(CoordAxisSign * UnitScaleFactor);

        axisCorrectionBasis = aiMatrix4x4(rightVec.x,   rightVec.y,   rightVec.z,   0.f,
                                          upVec.x,      upVec.y,      upVec.z,      0.f,
                                          forwardVec.x, forwardVec.y, forwardVec.z, 0.f,
                                          0.f,          0.f,          0.f,          1.f);
    }

    const GeometryFormat format = GetGeometryFormatForExtension(getExtension(fileName).substr(1).c_str());

    if (format == GeometryFormat::COUNT)
    {
        // unsupported
        return false;
    }

    // A failed cache load must not leave a stale count for ++ below
    target._animationCount = 0u;
    target._animations.clear();
    target._useDualQuatAnimation = true;

    bool hasSkinnedMesh = false;
    for ( U32 meshPointer = 0u; meshPointer < aiScenePointer->mNumMeshes && !hasSkinnedMesh; ++meshPointer )
    {
        hasSkinnedMesh = aiScenePointer->mMeshes[meshPointer]->mNumBones > 0u;
    }

    // Only skeletal animation is played back. A model that animates its nodes or morph targets loads in its rest pose.
    if ( aiScenePointer->HasAnimations() && !hasSkinnedMesh )
    {
        Console::warnfn( LOCALE_STR( "WARN_IMPORTER_ANIMATION_WITHOUT_SKIN" ), fileName );
    }

    if ( aiScenePointer->HasAnimations() && hasSkinnedMesh )
    {
        target._skeleton.reset( CreateBoneTree(aiScenePointer->mRootNode, nullptr) );
        // Every node of the model becomes a bone, and one bone buffer holds them all.
        if ( target._skeleton->hierarchyDepth() > Config::MAX_BONE_COUNT_PER_NODE )
        {
            Console::errorfn( LOCALE_STR( "ERROR_IMPORTER_BONE_LIMIT" ), modelPath, Config::MAX_BONE_COUNT_PER_NODE );
            return false;
        }

        U16 nextBoneIndex = 0u;
        for ( U32 meshPointer = 0u; meshPointer < aiScenePointer->mNumMeshes; ++meshPointer )
        {
            const aiMesh* mesh = aiScenePointer->mMeshes[meshPointer];
            for ( U32 n = 0; n < mesh->mNumBones; ++n )
            {
                const aiBone* bone = mesh->mBones[n];

                Bone* found = target._skeleton->find( _ID(bone->mName.data) );
                if( found == nullptr )
                {
                    Console::warnfn(LOCALE_STR("MISSING_BONE_IN_SKELETON"), bone->mName.C_Str());
                }
                else
                {
                    mat4<F32> offset;
                    AnimUtils::TransformMatrix( bone->mOffsetMatrix, offset );
                    const detail::BoneBindingStatus status = detail::RegisterBoneBinding( *found, offset, nextBoneIndex );
                    if ( status == detail::BoneBindingStatus::CONFLICT )
                    {
                        Console::errorfn( LOCALE_STR( "ERROR_IMPORTER_BONE_OFFSET_CONFLICT" ), modelPath,
                                          bone->mName.C_Str(), mesh->mName.C_Str() );
                        return false;
                    }
                    if ( status == detail::BoneBindingStatus::LIMIT_EXCEEDED )
                    {
                        Console::errorfn( LOCALE_STR( "ERROR_IMPORTER_BONE_LIMIT" ), modelPath,
                                          Config::MAX_BONE_COUNT_PER_NODE );
                        return false;
                    }
                }
            }
        }

        target._useDualQuatAnimation = !detail::BindPoseNeedsMatrixSkinning( *target._skeleton );

        for (U32 i = 0u; i < aiScenePointer->mNumAnimations; ++i)
        {
            const aiAnimation* animation = aiScenePointer->mAnimations[i];
            if (IS_ZERO(animation->mDuration))
            {
                Console::warnfn(LOCALE_STR("LOADED_0_LENGTH_ANIMATION"), animation->mName.C_Str());
            }
            else
            {
                const auto& evaluator = target._animations.emplace_back(std::make_unique<AnimEvaluator>(animation, i));

                if (evaluator->hasScaling())
                {
                    target._useDualQuatAnimation = false;
                }

                ++target._animationCount;
            }
        }
    }


    const U32 numMeshes = aiScenePointer->mNumMeshes;
    target._subMeshData.reserve(numMeshes);

    const U32 numChildren = PopulateNodeData(aiScenePointer->mRootNode, target._nodeData, axisCorrectionBasis);
    if ( numChildren == 0u && target._nodeData._meshIndices.empty() )
    {
        Console::errorfn( LOCALE_STR( "ERROR_IMPORTER_EMPTY_SCENE" ), fileName );
        return false;
    }

    constexpr U8 maxModelNameLength = 16;
    constexpr U8 maxMeshNameLength = 64;

    string modelName = stripExtension(fileName);
    if (modelName.length() > maxModelNameLength)
    {
        modelName = modelName.substr(0, maxModelNameLength);
    }

    const FileNameAndPath modelFile = splitPathToNameAndLocation(filePath / fileName);
    const ResourcePath& modelDirectory = modelFile._path;
    detail::TextureSearch textureSearch
    {
        ._modelDirectory = modelDirectory,
        ._textureFolderName = getTopLevelFolderName(modelDirectory),
        ._embeddedDirectory = detail::EmbeddedImageDirectory(fileName.c_str(), modelFile._fileName.c_str())
    };

    constexpr U32 NoMaterialSlot = U32_MAX;

    const size_t firstSubMesh = target._subMeshData.size();
    vector<const aiMesh*> subMeshSources;
    subMeshSources.reserve( numMeshes );

    // Submeshes often share materials. Each material is loaded once, by the first submesh that uses it.
    vector<U32> materialSlots( aiScenePointer->mNumMaterials, NoMaterialSlot );
    vector<size_t> materialOwners;

    for (U16 n = 0u; n < numMeshes; ++n)
    {
        const aiMesh* currentMesh = aiScenePointer->mMeshes[n];
        // Skip points and lines ... for now -Ionut
        if (currentMesh->mNumVertices == 0)
        {
            continue;
        }

        const string subMeshName = currentMesh->mName.length == 0 ? Util::StringFormat("submesh_{}", n) : currentMesh->mName.C_Str();
        const string fullName = Util::StringFormat("{}_{}_{}", subMeshName, n, modelName);

        Import::SubMeshData& subMeshTemp = target._subMeshData.emplace_back();
        subMeshSources.push_back( currentMesh );

        subMeshTemp.name(fullName.length() >= maxMeshNameLength ? fullName.substr(0, maxMeshNameLength - 1u).c_str() : fullName.c_str());

        subMeshTemp._index = n;
        subMeshTemp._boneCount = to_U8(currentMesh->mNumBones);

        U32& materialSlot = materialSlots[currentMesh->mMaterialIndex];
        if ( materialSlot == NoMaterialSlot )
        {
            materialSlot = to_U32( materialOwners.size() );
            materialOwners.push_back( target._subMeshData.size() - 1u );
        }
    }

    // Materials load first, one after another, since they share the texture search, its embedded image writes and the
    // source dependency record. Geometry needs them: their textures decide which UV sets a submesh keeps and how its
    // tangents are built.
    for ( const size_t ownerIndex : materialOwners )
    {
        Import::SubMeshData& owner = target._subMeshData[ownerIndex];
        detail::LoadSubMeshMaterial(owner._material,
                                    aiScenePointer,
                                    textureSearch,
                                    to_U16(subMeshSources[ownerIndex - firstSubMesh]->mMaterialIndex),
                                    Str<128>(owner.name().c_str()) + "_material",
                                    format,
                                    true,
                                    &target);
    }

    for ( size_t i = 0u; i < subMeshSources.size(); ++i )
    {
        const U32 materialIndex = subMeshSources[i]->mMaterialIndex;
        const size_t owner = materialOwners[materialSlots[materialIndex]];
        if ( owner == firstSubMesh + i )
        {
            continue;
        }

        Import::SubMeshData& subMesh = target._subMeshData[firstSubMesh + i];
        subMesh._material = target._subMeshData[owner]._material;
        // A material without a name of its own is named after its submesh
        aiString materialName;
        if ( AI_SUCCESS != aiScenePointer->mMaterials[materialIndex]->Get( AI_MATKEY_NAME, materialName ) )
        {
            subMesh._material.name( Str<128>( subMesh.name().c_str() ) + "_material" );
        }
    }

    // Each submesh checks its own copy, since submeshes that share a material can carry different UV sets
    for ( size_t i = 0u; i < subMeshSources.size(); ++i )
    {
        detail::ResolveUVSets( subMeshSources[i], target._subMeshData[firstSubMesh + i]._material );
    }

    for ( const string& cardMaterial : target._cardLoD._materials )
    {
        const auto usesCardMaterial = [&cardMaterial]( const Import::SubMeshData& subMesh )
        {
            return cardMaterial == subMesh._material.name().c_str();
        };
        if ( std::ranges::none_of( target._subMeshData, usesCardMaterial ) )
        {
            Console::warnfn( "Mesh '{}' has no material '{}' for its cardLoD settings", fileName, cardMaterial );
        }
    }

    // Geometry converts in parallel. Each task writes only its own submesh and reads the skeleton.
    ParallelForDescriptor descriptor = {};
    descriptor._iterCount = to_U32( subMeshSources.size() );
    descriptor._partitionSize = 1u;
    descriptor._priority = TaskPriority::HIGH;
    Parallel_For( context.taskPool( TaskPoolType::ASSET_LOADER ), descriptor, [&]( const U32 start, const U32 end )
    {
        for ( U32 subMesh = start; subMesh < end; ++subMesh )
        {
            detail::LoadSubMeshGeometry( subMeshSources[subMesh], target._subMeshData[firstSubMesh + subMesh], target );
        }
    } );

    detail::BuildGeometryBuffers(context, target);
    return true;
}

namespace detail
{

bool WrapModeFromAssimp(const I32 mapMode, TextureWrap& wrapOut) noexcept
{
    switch (mapMode)
    {
        case aiTextureMapMode_Wrap:   wrapOut = TextureWrap::REPEAT;        return true;
        case aiTextureMapMode_Clamp:  wrapOut = TextureWrap::CLAMP_TO_EDGE; return true;
        case aiTextureMapMode_Mirror: wrapOut = TextureWrap::MIRROR_REPEAT; return true;
        case aiTextureMapMode_Decal:  wrapOut = TextureWrap::CLAMP_TO_EDGE; return true; // Transparent border in Assimp's model
        default: break;
    }
    return false;
}

void BuildGeometryBuffers(PlatformContext& context, Import::ImportData& target)
{
    size_t indexCount = 0u, vertexCount = 0u;

    for (const Import::SubMeshData& data : target._subMeshData)
    {
        for ( U8 lod = 0u; lod < data._lodCount; ++lod )
        {
            indexCount += data._indices[lod].size();
        }
        vertexCount += data._vertices.size();
    }

    VertexBuffer::Descriptor descriptor
    {
        ._name = target.modelName(),
        ._smallIndices = vertexCount < U16_MAX,
        ._keepCPUData = true
    };

    target._vertexBuffer = context.gfx().newVB( descriptor );
    VertexBuffer* vb = target._vertexBuffer.get();

    vb->setVertexCount(vertexCount);
    vb->reserveIndexCount(indexCount);

    // The buffer has one layout: once a submesh has colours, the others store white so their base colour is unchanged
    const bool hasColour = std::ranges::any_of( target._subMeshData, []( const Import::SubMeshData& data )
    {
        return data._useAttribute[to_base( AttribLocation::COLOR )];
    } );
    // Same for the second UV set: submeshes whose textures all sample the first set store zeros
    const bool hasTexCoord1 = std::ranges::any_of( target._subMeshData, []( const Import::SubMeshData& data )
    {
        return data._useAttribute[to_base( AttribLocation::TEXCOORD1 )];
    } );
    // Same for tangents: submeshes without them store the vertex shader's default axis, not a zero that unpacks to (-1,-1,-1)
    const bool anyTangent = std::ranges::any_of( target._subMeshData, []( const Import::SubMeshData& data )
    {
        return data._useAttribute[to_base( AttribLocation::TANGENT )];
    } );

    U32 vertexOffset = 0u;
    for ( Import::SubMeshData& data : target._subMeshData )
    {
        const bool hasTexCoord = data._useAttribute[to_base( AttribLocation::TEXCOORD )];
        const bool hasTangent  = data._useAttribute[to_base( AttribLocation::TANGENT )];
        const bool hasBones    = data._useAttribute[to_base( AttribLocation::BONE_INDICE )] && 
                                 data._useAttribute[to_base( AttribLocation::BONE_WEIGHT )];

        for ( U8 lod = 0u; lod < data._lodCount; ++lod )
        {
            const size_t idxCount = data._indices[lod].size();

            DIVIDE_ASSERT(idxCount != 0u);

            data._triangles[lod].reserve(idxCount / 3);
            const auto& indices = data._indices[lod];
            for (size_t i = 0u; i < idxCount; i += 3u)
            {
                const uint3 triangleTemp = data._triangles[lod].emplace_back
                (
                    indices[i + 0] + vertexOffset,
                    indices[i + 1] + vertexOffset,
                    indices[i + 2] + vertexOffset
                );

                vb->addIndex(triangleTemp[0]);
                vb->addIndex(triangleTemp[1]);
                vb->addIndex(triangleTemp[2]);
            }

            data._partitionIDs[lod] = vb->partitionBuffer();
        }

        const U32 vertCount = to_U32(data._vertices.size());

        for (U32 i = 0u; i < vertCount; ++i)
        {
            const Import::SubMeshData::Vertex& vert = data._vertices[i];

            const U32 idx = i + vertexOffset;

            vb->modifyPositionValue(idx, vert.position);
            vb->modifyNormalValue(idx, vert.normal);

            if (hasTexCoord)
            {
                vb->modifyTexCoordValue(idx, vert.texcoord.xy);
            }
            if (hasTexCoord1)
            {
                vb->modifyTexCoord1Value(idx, vert.texcoord1);
            }
            if (hasTangent)
            {
                vb->modifyTangentValue(idx, vert.tangent.xyz, vert.tangent.w);
            }
            else if (anyTangent)
            {
                vb->modifyTangentValue(idx, detail::DefaultTangentFor(vert.normal), 1.f);
            }
            if (hasColour)
            {
                vb->modifyColourValue(idx, VertexBuffer::PackColour(vert.colour));
            }
            if (hasBones)
            {
                vb->modifyBoneIndices(idx, vert.indices);
                vb->modifyBoneWeights(idx, vert.weights);
            }
        }

        vertexOffset += vertCount;
    } //submesh data
}

void ResolveUVSets(const aiMesh* source, Import::MaterialData& material)
{
    for (Import::TextureEntry& texture : material._textures)
    {
        if (texture.textureName().empty() || texture.uvSet() == 0u)
        {
            continue;
        }

        if (texture.uvSet() >= Import::MAX_UV_SETS || source->mTextureCoords[texture.uvSet()] == nullptr)
        {
            Console::warnfn(LOCALE_STR("MATERIAL_TEXTURE_UV_SET_MISSING"), material.name().c_str(), texture.textureName().c_str(), texture.uvSet());
            texture.uvSet(0u);
        }
    }
}

void GenerateTangents( vector<Import::SubMeshVertex>& vertices,
                       vector<U32>& indices,
                       const U8 uvSet,
                       const UVTransform& normalTransform )
{
    const auto sampleUV = [uvSet]( const Import::SubMeshVertex& vertex ) noexcept
    {
        return uvSet == 0u ? float2{ vertex.texcoord.x, vertex.texcoord.y } : vertex.texcoord1;
    };
    const auto applyUV = []( const UVAffine& affine, const float2& uv ) noexcept
    {
        return float2{ affine._row0.x * uv.x + affine._row0.y * uv.y + affine._row0.z,
                       affine._row1.x * uv.x + affine._row1.y * uv.y + affine._row1.z };
    };

    const UVAffine affine = ToAffine( normalTransform );
    vector<float3> tanSum( vertices.size(), float3{} );
    vector<float3> bitSum( vertices.size(), float3{} );
    // 0 = unset, ±1 = locked handedness for the contributions already in that slot
    vector<I8> handSign( vertices.size(), I8_ZERO );
    // The copy of a source corner that holds the opposite handedness, shared by every face that needs it
    vector<U32> mirrored( vertices.size(), U32_MAX );

    for ( size_t i = 0u; i + 2u < indices.size(); i += 3u )
    {
        U32 corner[3]{ indices[i + 0u], indices[i + 1u], indices[i + 2u] };

        const float3& v0 = vertices[corner[0]].position;
        const float3& v1 = vertices[corner[1]].position;
        const float3& v2 = vertices[corner[2]].position;

        const float2 uv0 = applyUV( affine, sampleUV( vertices[corner[0]] ) );
        const float2 uv1 = applyUV( affine, sampleUV( vertices[corner[1]] ) );
        const float2 uv2 = applyUV( affine, sampleUV( vertices[corner[2]] ) );

        const float3 deltaPos1 = v1 - v0;
        const float3 deltaPos2 = v2 - v0;
        const float2 deltaUV1 = uv1 - uv0;
        const float2 deltaUV2 = uv2 - uv0;

        const F32 denom = deltaUV1.x * deltaUV2.y - deltaUV1.y * deltaUV2.x;
        // Scale-aware: tiny UV islands stay valid; only skip genuinely singular UV triangles
        const F32 maxAbsUV = std::max( std::max( std::abs( deltaUV1.x ), std::abs( deltaUV1.y ) ),
                                       std::max( std::abs( deltaUV2.x ), std::abs( deltaUV2.y ) ) );
        if ( maxAbsUV == 0.f || std::abs( denom ) < EPSILON_F32 * maxAbsUV * maxAbsUV )
        {
            continue;
        }

        const F32 r = 1.0f / denom;
        const float3 faceTangent = (deltaPos1 * deltaUV2.y - deltaPos2 * deltaUV1.y) * r;
        const float3 faceBitangent = (deltaPos2 * deltaUV1.x - deltaPos1 * deltaUV2.x) * r;

        for ( U8 c = 0u; c < 3u; ++c )
        {
            U32 idx = corner[c];
            const F32 hand = TangentHandedness( vertices[idx].normal, faceTangent, faceBitangent );
            const I8 sign = hand < 0.f ? I8{ -1 } : I8_ONE;

            if ( handSign[idx] == I8_ZERO )
            {
                handSign[idx] = sign;
            }
            else if ( handSign[idx] != sign )
            {
                // Opposite handedness on a shared corner: keep a separate frame
                if ( mirrored[idx] == U32_MAX )
                {
                    mirrored[idx] = to_U32( vertices.size() );
                    vertices.push_back( vertices[corner[c]] );
                    tanSum.emplace_back();
                    bitSum.emplace_back();
                    handSign.push_back( sign );
                    mirrored.push_back( U32_MAX );
                }
                idx = mirrored[idx];
                indices[i + c] = idx;
                corner[c] = idx;
            }

            tanSum[idx] += faceTangent;
            bitSum[idx] += faceBitangent;
        }
    }

    for ( size_t i = 0u; i < vertices.size(); ++i )
    {
        if ( handSign[i] == I8_ZERO )
        {
            vertices[i].tangent.set( WORLD_X_AXIS.x, WORLD_X_AXIS.y, WORLD_X_AXIS.z, 1.f );
            continue;
        }

        float3 tangent = tanSum[i] - vertices[i].normal * Dot( vertices[i].normal, tanSum[i] );
        tangent = UnitOrFallback( tangent, WORLD_X_AXIS );
        const F32 handedness = TangentHandedness( vertices[i].normal, tangent, bitSum[i] );
        vertices[i].tangent.set( tangent.x, tangent.y, tangent.z, handedness );
    }
}

void LoadSubMeshGeometry(const aiMesh* source, Import::SubMeshData& subMeshData, Import::ImportData& target)
{
    subMeshData._maxPos = { source->mAABB.mMax.x, source->mAABB.mMax.y, source->mAABB.mMax.z };
    subMeshData._minPos = { source->mAABB.mMin.x, source->mAABB.mMin.y, source->mAABB.mMin.z };

    vector<U32> input_indices(source->mNumFaces * 3u);
    for (U32 j = 0u, k = 0u; k < source->mNumFaces; ++k)
    {
        const U32* indices = source->mFaces[k].mIndices;
        // guaranteed to be 3 thanks to aiProcess_Triangulate 
        input_indices[j++] = indices[0];
        input_indices[j++] = indices[1];
        input_indices[j++] = indices[2];
    }

    vector<Import::SubMeshData::Vertex> vertices(source->mNumVertices);
    for (U32 j = 0u; j < source->mNumVertices; ++j)
    {
        const aiVector3D position = source->mVertices[j];
        const aiVector3D normal = source->mNormals[j];

        vertices[j].position.set( position.x, position.y, position.z );
        vertices[j].normal = UnitOrFallback( float3{ normal.x, normal.y, normal.z }, WORLD_Y_AXIS );
    }
    subMeshData._useAttribute[to_base( AttribLocation::POSITION )] = true;
    subMeshData._useAttribute[to_base( AttribLocation::NORMAL )] = true;

    if (source->mTextureCoords[0] != nullptr)
    {
        for (U32 j = 0u; j < source->mNumVertices; ++j)
        {
            const aiVector3D texCoord = source->mTextureCoords[0][j];
            vertices[j].texcoord.set(texCoord.x, texCoord.y, texCoord.z);
        }
        subMeshData._useAttribute[to_base( AttribLocation::TEXCOORD )] = true;
    }

    if (Import::SamplesUVSet(subMeshData._material, 1u))
    {
        for (U32 j = 0u; j < source->mNumVertices; ++j)
        {
            const aiVector3D texCoord = source->mTextureCoords[1][j];
            vertices[j].texcoord1.set(texCoord.x, texCoord.y);
        }
        subMeshData._useAttribute[to_base( AttribLocation::TEXCOORD1 )] = true;
    }

    if (source->mColors[0] != nullptr)
    {
        for (U32 j = 0u; j < source->mNumVertices; ++j)
        {
            const aiColor4D& colour = source->mColors[0][j];
            vertices[j].colour.set(colour.r, colour.g, colour.b, colour.a);
        }
        subMeshData._useAttribute[to_base( AttribLocation::COLOR )] = true;
    }

    // Skin before tangent generation: a corner split for opposite handedness copies the vertex, weights included
    if (source->mNumBones > 0u && target._skeleton != nullptr)
    {
        if (source->mNumBones >= Config::MAX_BONE_COUNT_PER_NODE )
        {
            Console::errorfn( LOCALE_STR( "SUBMESH_TOO_MANY_BONES" ), subMeshData.name().c_str(), source->mNumBones, Config::MAX_BONE_COUNT_PER_NODE , Config::MAX_BONE_COUNT_PER_NODE );
        }

        for ( U32 boneIndex = 0u; boneIndex < source->mNumBones; ++boneIndex )
        {

            Bone* bone = target._skeleton->find(_ID(source->mBones[boneIndex]->mName.data));
            if ( bone == nullptr )
            {
                // We may have bad data that should've been caught (or warned about) at load time
                continue;
            }

            DIVIDE_ASSERT( bone->_boneID != Bone::INVALID_BONE_IDX );

            aiVertexWeight* weights = source->mBones[boneIndex]->mWeights;

            const U32 numWeights = source->mBones[boneIndex]->mNumWeights;
            for ( U32 weightIndex = 0u; weightIndex < numWeights; ++weightIndex )
            {
                const U32 vertexId = weights[weightIndex].mVertexId;
                Import::SubMeshData::Vertex& vertex = vertices[vertexId];

                DIVIDE_ASSERT(vertex.weightCount < 4u);
                {
                    vertex.weights[vertex.weightCount] = weights[weightIndex].mWeight;
                    vertex.indices[vertex.weightCount] = bone->_boneID;
                    ++vertex.weightCount;
                }
            }
        }

        subMeshData._useAttribute[to_base( AttribLocation::BONE_INDICE )] = true;
        subMeshData._useAttribute[to_base( AttribLocation::BONE_WEIGHT )] = true;
    }

    if (source->mTangents != nullptr)
    {
        for (U32 j = 0u; j < source->mNumVertices; ++j)
        {
            const aiVector3D& sourceTangent = source->mTangents[j];
            const float3 tangent = UnitOrFallback( float3{ sourceTangent.x, sourceTangent.y, sourceTangent.z }, WORLD_X_AXIS );
            F32 handedness = 1.f;
            if ( source->mBitangents != nullptr )
            {
                const aiVector3D& bitangent = source->mBitangents[j];
                handedness = TangentHandedness( vertices[j].normal, tangent, float3{ bitangent.x, bitangent.y, bitangent.z } );
            }
            vertices[j].tangent.set( tangent.x, tangent.y, tangent.z, handedness );
        }
        subMeshData._useAttribute[to_base( AttribLocation::TANGENT )] = true;
    }
    else
    {
        const Import::TextureEntry& normalMap = subMeshData._material._textures[to_base( TextureSlot::NORMALMAP )];
        const U8 tangentUVSet = (!normalMap.textureName().empty() && normalMap.uvSet() == 1u &&
                                 subMeshData._useAttribute[to_base( AttribLocation::TEXCOORD1 )])
                                    ? 1u
                                    : 0u;
        if ( (tangentUVSet == 0u && subMeshData._useAttribute[to_base( AttribLocation::TEXCOORD )]) ||
             (tangentUVSet == 1u && subMeshData._useAttribute[to_base( AttribLocation::TEXCOORD1 )]) )
        {
            GenerateTangents( vertices, input_indices, tangentUVSet, normalMap.uvTransform() );
            subMeshData._useAttribute[to_base( AttribLocation::TANGENT )] = true;
        }
        else
        {
            Console::d_printfn(LOCALE_STR("SUBMESH_NO_TANGENT"), subMeshData.name().c_str());
        }
    }

    OptimiseSubMeshGeometry( input_indices, vertices, subMeshData );

    if ( target._cardLoD.appliesTo( subMeshData._material.name() ) )
    {
        // Joint bounds and hit volumes read every vertex, so enlarged copies would widen them
        if ( subMeshData._boneCount > 0u )
        {
            Console::warnfn( "Submesh '{}' is skinned and cannot have card levels. It keeps its simplified levels", subMeshData.name().c_str() );
        }
        else if ( Import::BuildCardLoDs( subMeshData, target._cardLoD._maxScale, target._cardLoD._fullness ) == 0u )
        {
            Console::warnfn( "Submesh '{}' has no separate cards to drop. It keeps its simplified levels", subMeshData.name().c_str() );
        }
    }
}

void OptimiseSubMeshGeometry( vector<U32>& indices, vector<Import::SubMeshData::Vertex>& vertices, Import::SubMeshData& subMeshData )
{
    // Allow up to 2% worse ACMR to get more reordering opportunities for overdraw
    constexpr F32 kOverdrawThreshold = 1.02f;
    // Relative to the mesh extents
    constexpr F32 kLoDTargetError = 1e-2f;
    // A level must drop at least this fraction of the previous level's indices to be kept
    constexpr F32 kMinLoDReduction = 0.05f;
    constexpr std::array<F32, Import::MAX_LOD_LEVELS> kLoDIndexRatios{ 1.f, 0.75f, 0.5f, 0.25f };
    constexpr size_t kVertexStride = sizeof( Import::SubMeshData::Vertex );
    // meshoptimizer's suggested normal weight. UVs stay unweighted: their error is in texture space, so a fixed weight
    // over-constrains tiled textures, and UV seams are already preserved as topology.
    constexpr std::array<F32, 3> kNormalErrorWeights{ 0.5f, 0.5f, 0.5f };

    subMeshData._lodCount = 0u;
    for ( vector<U32>& lodIndices : subMeshData._indices )
    {
        lodIndices.clear();
    }

    if ( indices.empty() || vertices.empty() )
    {
        subMeshData._vertices.clear();
        return;
    }

    {
        // Compare members rather than whole vertices: padding bytes are indeterminate and would stop equal vertices from welding.
        const Import::SubMeshData::Vertex& first = vertices.front();
        const meshopt_Stream vertexStreams[]
        {
            { &first.position.x,  3u * sizeof( F32 ), kVertexStride },
            { &first.normal.x,    3u * sizeof( F32 ), kVertexStride },
            { &first.tangent.x,   4u * sizeof( F32 ), kVertexStride },
            { &first.colour.x,    4u * sizeof( F32 ), kVertexStride },
            { &first.texcoord.x,  3u * sizeof( F32 ), kVertexStride },
            { &first.texcoord1.x, 2u * sizeof( F32 ), kVertexStride },
            { &first.weights.x,   4u * sizeof( F32 ), kVertexStride },
            { &first.indices.x,   4u * sizeof( U8 ),  kVertexStride },
            { &first.weightCount, sizeof( U8 ),       kVertexStride }
        };

        vector<U32> remap( vertices.size() );
        const size_t uniqueVertexCount = meshopt_generateVertexRemapMulti( remap.data(), indices.data(), indices.size(), vertices.size(),
                                                                           vertexStreams, std::size( vertexStreams ) );

        subMeshData._indices[0].resize( indices.size() );
        meshopt_remapIndexBuffer( subMeshData._indices[0].data(), indices.data(), indices.size(), remap.data() );
        indices.clear();

        subMeshData._vertices.resize( uniqueVertexCount );
        meshopt_remapVertexBuffer( subMeshData._vertices.data(), vertices.data(), vertices.size(), kVertexStride, remap.data() );
        vertices.clear();
    }

    const F32* positions = &subMeshData._vertices[0].position.x;
    const F32* normals = &subMeshData._vertices[0].normal.x;
    const size_t vertexCount = subMeshData._vertices.size();

    const auto optimiseIndexOrder = [positions, vertexCount]( vector<U32>& lodIndices )
    {
        meshopt_optimizeVertexCache( lodIndices.data(), lodIndices.data(), lodIndices.size(), vertexCount );
        meshopt_optimizeOverdraw( lodIndices.data(), lodIndices.data(), lodIndices.size(), positions, vertexCount, kVertexStride, kOverdrawThreshold );
    };

    const vector<U32>& lod0 = subMeshData._indices[0];
    optimiseIndexOrder( subMeshData._indices[0] );
    subMeshData._lodCount = 1u;

    if ( lod0.size() >= g_minIndexCountForAutoLoD )
    {
        // Every level is simplified from LoD 0 so errors don't accumulate down the chain.
        // Borders are locked because sibling submeshes share their open edges.
        for ( U8 lod = 1u; lod < Import::MAX_LOD_LEVELS; ++lod )
        {
            const size_t previousCount = subMeshData._indices[lod - 1u].size();
            const size_t targetCount = to_size( to_F32( lod0.size() ) * kLoDIndexRatios[lod] ) / 3u * 3u;

            vector<U32>& lodIndices = subMeshData._indices[lod];
            lodIndices.resize( lod0.size() );
            const size_t simplifiedCount = meshopt_simplifyWithAttributes( lodIndices.data(), lod0.data(), lod0.size(), positions, vertexCount, kVertexStride,
                                                                           normals, kVertexStride, kNormalErrorWeights.data(), kNormalErrorWeights.size(), nullptr,
                                                                           targetCount, kLoDTargetError, meshopt_SimplifyLockBorder, nullptr );

            if ( simplifiedCount == 0u || to_F32( simplifiedCount ) > to_F32( previousCount ) * (1.f - kMinLoDReduction) )
            {
                lodIndices.clear();
                break;
            }

            lodIndices.resize( simplifiedCount );
            optimiseIndexOrder( lodIndices );
            ++subMeshData._lodCount;
        }
    }

    // All levels share one vertex buffer. Ordering fetches coarsest level first keeps each lower LoD in a compact prefix.
    vector<U32> combinedIndices;
    for ( U8 lod = subMeshData._lodCount; lod > 0u; --lod )
    {
        const vector<U32>& lodIndices = subMeshData._indices[lod - 1u];
        combinedIndices.insert( combinedIndices.end(), lodIndices.begin(), lodIndices.end() );
    }

    vector<U32> fetchRemap( vertexCount );
    const size_t usedVertexCount = meshopt_optimizeVertexFetchRemap( fetchRemap.data(), combinedIndices.data(), combinedIndices.size(), vertexCount );
    for ( U8 lod = 0u; lod < subMeshData._lodCount; ++lod )
    {
        vector<U32>& lodIndices = subMeshData._indices[lod];
        meshopt_remapIndexBuffer( lodIndices.data(), lodIndices.data(), lodIndices.size(), fetchRemap.data() );
    }

    vector<Import::SubMeshData::Vertex> fetchOrderedVertices( usedVertexCount );
    meshopt_remapVertexBuffer( fetchOrderedVertices.data(), subMeshData._vertices.data(), vertexCount, kVertexStride, fetchRemap.data() );
    subMeshData._vertices = MOV( fetchOrderedVertices );
}

float3 UnitOrFallback( const float3& source, const float3& fallback ) noexcept
{
    const F32 lengthSq = source.lengthSquared();
    if ( !std::isfinite( lengthSq ) || lengthSq < EPSILON_F32 )
    {
        return fallback;
    }

    const F32 inverseLength = 1.f / std::sqrt( lengthSq );
    return float3{ CLAMPED( source.x * inverseLength, -1.f, 1.f ),
                   CLAMPED( source.y * inverseLength, -1.f, 1.f ),
                   CLAMPED( source.z * inverseLength, -1.f, 1.f ) };
}

F32 TangentHandedness( const float3& normal, const float3& tangent, const float3& bitangent ) noexcept
{
    return Dot( Cross( normal, tangent ), bitangent ) < 0.f ? -1.f : 1.f;
}

float3 DefaultTangentFor( const float3& normal ) noexcept
{
    // Mirrors computeTBN in lightingDefaults.vert for a tangent-less mesh at uniform scale
    float3 decodedNormal = Util::UNPACK_VEC3( Util::PACK_VEC3( normal ) );
    decodedNormal.normalize();

    float3 tangent = WORLD_X_AXIS - decodedNormal * Dot( WORLD_X_AXIS, decodedNormal );
    if ( tangent.lengthSquared() < 1e-12f )
    {
        const float3 axis = std::abs( decodedNormal.y ) < 0.999f ? WORLD_Y_AXIS : WORLD_X_AXIS;
        tangent = Cross( axis, decodedNormal );
    }

    return UnitOrFallback( tangent, WORLD_X_AXIS );
}

bool UseFlatNormals( const aiScene& scene, const bool isGLTF ) noexcept
{
    if ( !isGLTF )
    {
        return false;
    }

    for ( U32 i = 0u; i < scene.mNumMeshes; ++i )
    {
        const aiMesh* mesh = scene.mMeshes[i];
        if ( mesh->mNormals == nullptr && mesh->mNumBones > 0u )
        {
            return false;
        }
    }

    return true;
}

ResourcePath EmbeddedImageDirectory(const std::string_view modelName, const std::string_view modelFileName)
{
    // The texture cache mirrors this path and adds its own suffixes: the model's full path would not fit in MAX_PATH.
    const string modelPath{ modelName };
    string lowercaseModelFileName{ modelFileName };
    for ( char& character : lowercaseModelFileName )
    {
        if ( character >= 'A' && character <= 'Z' )
        {
            character = static_cast<char>( character + ( 'a' - 'A' ) );
        }
    }
    return Paths::g_geometryCacheLocation / "embedded" / Util::StringFormat("{}-{:016x}", lowercaseModelFileName, _ID(modelPath.c_str()));
}

string DecodeURI(const std::string_view uri)
{
    const auto hexValue = [](const char c) noexcept -> I32
    {
        if (c >= '0' && c <= '9')
        {
            return c - '0';
        }
        if (c >= 'a' && c <= 'f')
        {
            return c - 'a' + 10;
        }
        if (c >= 'A' && c <= 'F')
        {
            return c - 'A' + 10;
        }
        return -1;
    };

    string decoded;
    decoded.reserve(uri.size());
    for (size_t i = 0u; i < uri.size(); ++i)
    {
        if (uri[i] == '%' && i + 2u < uri.size())
        {
            const I32 high = hexValue(uri[i + 1u]);
            const I32 low = hexValue(uri[i + 2u]);
            if (high >= 0 && low >= 0)
            {
                decoded.push_back(std::bit_cast<char>(to_U8((high << 4) | low)));
                i += 2u;
                continue;
            }
        }
        decoded.push_back(uri[i]);
    }
    return decoded;
}

string EmbeddedImageExtension(const std::string_view formatHint, const std::span<const Byte> data)
{
    const auto startsWith = [&data](const std::initializer_list<U8> magic) noexcept
    {
        if (data.size() < magic.size())
        {
            return false;
        }
        size_t i = 0u;
        for (const U8 value : magic)
        {
            if (std::to_integer<U8>(data[i++]) != value)
            {
                return false;
            }
        }
        return true;
    };

    // The bytes decide: a model can label an image with the wrong type.
    if (startsWith({ 0x89u, 'P', 'N', 'G' }))
    {
        return "png";
    }
    if (startsWith({ 0xFFu, 0xD8u, 0xFFu }))
    {
        return "jpg";
    }
    if (startsWith({ 0xABu, 'K', 'T', 'X', ' ', '2', '0' }))
    {
        return "ktx2";
    }
    if (startsWith({ 'R', 'I', 'F', 'F' }) && data.size() >= 12u &&
        std::to_integer<U8>(data[8]) == 'W' && std::to_integer<U8>(data[9]) == 'E' &&
        std::to_integer<U8>(data[10]) == 'B' && std::to_integer<U8>(data[11]) == 'P')
    {
        return "webp";
    }

    string extension;
    for (const char c : formatHint)
    {
        const bool isLower = c >= 'a' && c <= 'z';
        const bool isUpper = c >= 'A' && c <= 'Z';
        const bool isDigit = c >= '0' && c <= '9';
        if (!isLower && !isUpper && !isDigit)
        {
            extension.clear();
            break;
        }
        extension.push_back(isUpper ? std::bit_cast<char>(to_U8(c - 'A' + 'a')) : c);
    }
    return extension;
}

bool FindTextureFile(const aiScene* source,
                     TextureSearch& search,
                     const std::string_view authoredName,
                     ResourcePath& pathOut,
                     string& nameOut,
                     vector<ResourcePath>* missedProbesOut)
{
    constexpr const char* g_backupImageExtensions[] =
    {
        "png", "jpg", "jpeg", "tga", "dds"
    };

    // 1: an image stored inside the model file (glTF binary, FBX). It is written next to the geometry cache so the
    //    texture loader and the DDS cache see an ordinary file.
    const string authored{ authoredName };
    if (source != nullptr)
    {
        const auto [embedded, embeddedIndex] = source->GetEmbeddedTextureAndIndex(authored.c_str());
        const bool isCompressedImage = embedded != nullptr && embedded->mHeight == 0u && embedded->pcData != nullptr &&
                                       embedded->mWidth != 0u && embeddedIndex >= 0;
        const std::span<const Byte> data = isCompressedImage
            ? std::span<const Byte>{ reinterpret_cast<const Byte*>(embedded->pcData), to_size(embedded->mWidth) }
            : std::span<const Byte>{};
        const string extension = isCompressedImage ? EmbeddedImageExtension(embedded->achFormatHint, data) : string{};

        // An uncompressed or unrecognised embedded image is not usable: a file on disk may still be.
        if (!extension.empty())
        {
            const size_t index = to_size(embeddedIndex);
            if (search._embeddedWritten.size() <= index)
            {
                search._embeddedWritten.resize(index + 1u, U8_ZERO);
            }

            nameOut = Util::StringFormat("{}.{}", index, extension);
            pathOut = search._embeddedDirectory;
            if (search._embeddedWritten[index] == U8_ZERO)
            {
                if (createDirectory(search._embeddedDirectory) != FileError::NONE)
                {
                    search._embeddedWriteFailed = true;
                    return false;
                }

                const std::span<const Byte> parts[]{ data };
                if (writeFileReplacing(search._embeddedDirectory, nameOut, parts) != FileError::NONE)
                {
                    search._embeddedWriteFailed = true;
                    return false;
                }
                search._embeddedWritten[index] = U8_ONE;
            }
            return true;
        }
    }

    const auto probe = [missedProbesOut]( const ResourcePath& fullPath ) -> bool
    {
        if ( fileExists( fullPath ) )
        {
            return true;
        }
        if ( missedProbesOut != nullptr )
        {
            missedProbesOut->push_back( fullPath );
        }
        return false;
    };

    string normalised = authored;
    std::replace(normalised.begin(), normalised.end(), '\\', '/');

    // 2: next to the model file, at the path the model authored. This is what glTF specifies, and it keeps a model
    //    folder self-contained. Absolute paths are left to the legacy lookup below, which only keeps their file name.
    const bool isRelative = !normalised.empty() && normalised.front() != '/' && normalised.find(':') == string::npos;
    if (isRelative && !search._modelDirectory.empty())
    {
        const string decoded = DecodeURI(normalised);
        const string* candidates[]{ &normalised, &decoded };
        const size_t candidateCount = decoded == normalised ? 1u : 2u;
        for (size_t i = 0u; i < candidateCount; ++i)
        {
            const ResourcePath fullPath = search._modelDirectory / *candidates[i];
            if (probe(fullPath))
            {
                const FileNameAndPath split = splitPathToNameAndLocation(fullPath);
                pathOut = split._path;
                nameOut = split._fileName.c_str();
                return true;
            }
        }
    }

    // 3: the textures location, first at the authored path and then by name in the folder named after the model's own.
    string fileName = normalised;
    const size_t separator = fileName.rfind('/');
    const size_t extension = fileName.rfind('.');
    for (size_t i = 0; i < fileName.size(); ++i)
    {
        const bool inDirectory = separator != string::npos && i < separator;
        char& c = fileName[i];
        const bool inExtension = i >= extension && (separator == string::npos || extension > separator);
        if ((inDirectory || inExtension) && c >= 'A' && c <= 'Z')
        {
            c += 'a' - 'A';
        }
    }
    const bool hasExtension = extension != string::npos && (separator == string::npos || extension > separator);
    const string fileNameStem = hasExtension ? fileName.substr(0, extension) : fileName;

    const auto tryRoot = [&]( const ResourcePath& root ) -> bool
    {
        if ( probe( root / fileName ) )
        {
            pathOut = root;
            nameOut = fileName;
            return true;
        }
        // Backup extensions
        for ( const char* ext : g_backupImageExtensions )
        {
            const string candidate = fileNameStem + "." + ext;
            if ( candidate != fileName && probe( root / candidate ) )
            {
                pathOut = root;
                nameOut = candidate;
                return true;
            }
        }
        return false;
    };

    return tryRoot( Paths::g_texturesLocation ) || tryRoot( Paths::g_texturesLocation / search._textureFolderName );
}

void LoadSubMeshMaterial(Import::MaterialData& material,
                         const aiScene* source,
                         TextureSearch& textureSearch,
                         const U16 materialIndex,
                         const Str<128>& materialName,
                         const GeometryFormat format,
                         bool convertHeightToBumpMap,
                         Import::ImportData* sourceDependencies)
{

    const aiMaterial* mat = source->mMaterials[materialIndex];
    material.index(materialIndex);

    aiString gltfAlphaMode;
    const bool isGLTFMaterial = AI_SUCCESS == mat->Get(AI_MATKEY_GLTF_ALPHAMODE, gltfAlphaMode);

    // ------------------------------- Part 1: Material properties --------------------------------------------
    bool legacyShading = true;
    { // Load shading mode. A material without a shading model is legacy content
        aiString matName;
        if (AI_SUCCESS == mat->Get(AI_MATKEY_NAME, matName)) {
            material.name(matName.C_Str());
        } else {
            material.name(materialName);
        }

        I32 shadingModel = 0, flags = 0;
        ShadingMode shadingMode = ShadingMode::PBR_MR;
        if (AI_SUCCESS == aiGetMaterialInteger(mat, AI_MATKEY_SHADING_MODEL, &shadingModel) && detail::AssimpShadingMode(shadingModel, shadingMode)) {
            legacyShading = detail::IsLegacyShadingModel(shadingModel);
        }
        material.shadingMode(shadingMode);
        if (!legacyShading && material.shadingMode() == ShadingMode::PBR_MR) {
            //From Assimp:
            /** Physically-Based Rendering (PBR) shading using
            * Bidirectional scattering/reflectance distribution function (BSDF/BRDF)
            * There are multiple methods under this banner, and model files may provide
            * data for more than one PBR-BRDF method.
            * Applications should use the set of provided properties to determine which
            * of their preferred PBR rendering methods are likely to be available
            * eg:
            * - If AI_MATKEY_METALLIC_FACTOR is set, then a Metallic/Roughness is available
            * - If AI_MATKEY_GLOSSINESS_FACTOR is set, then a Specular/Glossiness is available
            * Note that some PBR methods allow layering of techniques
            */
            F32 temp = 0.f;
            if (AI_SUCCESS == aiGetMaterialFloat(mat, AI_MATKEY_GLOSSINESS_FACTOR, &temp)) {
                material.shadingMode(ShadingMode::PBR_SG);
            } else {
                DIVIDE_ASSERT(AI_SUCCESS == aiGetMaterialFloat(mat, AI_MATKEY_METALLIC_FACTOR, &temp));
            }
        }
        aiGetMaterialInteger(mat, AI_MATKEY_TEXFLAGS_DIFFUSE(0), &flags);
        const bool hasIgnoreAlphaFlag = (flags & aiTextureFlags_IgnoreAlpha) != 0;
        if (hasIgnoreAlphaFlag) {
            material.ignoreTexDiffuseAlpha(true);
        }
        const bool hasUseAlphaFlag = (flags & aiTextureFlags_UseAlpha) != 0;
        if (hasUseAlphaFlag) {
            material.ignoreTexDiffuseAlpha(false);
        }
    }

    {// Load diffuse colour
        material.baseColour(FColour4(0.8f, 0.8f, 0.8f, 1.f));
        aiColor4D diffuse;
        if (AI_SUCCESS == aiGetMaterialColor(mat, AI_MATKEY_COLOR_DIFFUSE, &diffuse)) {
            material.baseColour(FColour4(diffuse.r, diffuse.g, diffuse.b, diffuse.a));
        } else {
            Console::d_printfn(LOCALE_STR("MATERIAL_NO_DIFFUSE"), materialName.c_str());
        }
        // Load material opacity value. Shouldn't really be used since we can use opacity maps for this
        F32 alpha = 1.0f;
        bool set = false;

        if (AI_SUCCESS == aiGetMaterialFloat(mat, AI_MATKEY_OPACITY, &alpha)) {
            set = true;
        } else  if (AI_SUCCESS == aiGetMaterialFloat(mat, AI_MATKEY_TRANSPARENCYFACTOR, &alpha)) {
            alpha = 1.f - alpha;
            set = true;
        }

        // glTF: Assimp's opacity is the alpha of the base colour factor again, so applying it would square that alpha.
        if (set && alpha > 0.f && alpha < 1.f && !isGLTFMaterial)
        {
            FColour4 base = material.baseColour();
            base.a *= alpha;
            material.baseColour(base);
        }

        // glTF states how alpha is drawn, so nothing has to be guessed from the textures.
        if (isGLTFMaterial)
        {
            material.alphaMode(Import::AlphaModeFromGLTF(gltfAlphaMode.C_Str()));
            if (material.alphaMode() == Import::AlphaMode::CUTOUT)
            {
                F32 cutoff = 0.5f;
                if (AI_SUCCESS != aiGetMaterialFloat(mat, AI_MATKEY_GLTF_ALPHACUTOFF, &cutoff))
                {
                    cutoff = 0.5f;
                }
                material.alphaCutoff(cutoff);
            }
        }

        F32 transmission = 0.f;
        if (AI_SUCCESS == aiGetMaterialFloat(mat, AI_MATKEY_TRANSMISSION_FACTOR, &transmission))
        {
            material.transmission(CLAMPED_01(transmission));
        }
    }

    { // Load specular colour: the F0 of specular-glossiness materials
        aiColor4D specular = {1.f, 1.f, 1.f, 1.f};
        aiGetMaterialColor(mat, AI_MATKEY_COLOR_SPECULAR, &specular);
        material.specular({ specular.r, specular.g, specular.b });
    }
    { // Load emissive colour
        material.emissive(FColour3(0.f, 0.f, 0.f));
        aiColor4D emissive;
        if (AI_SUCCESS == aiGetMaterialColor(mat, AI_MATKEY_COLOR_EMISSIVE, &emissive)) {
            material.emissive(FColour3(emissive.r, emissive.g, emissive.b));
        }
    }
    // The imported ambient colour is ignored on purpose: ambient is set manually in the editor
    material.ambient(FColour3(0.f, 0.f, 0.f));
    // Assimp stores the Phong exponent in AI_MATKEY_SHININESS, except that its ASE loader multiplies the file's value.
    // A missing exponent converts to a fully rough surface.
    F32 legacyExponent = 0.f, legacySpecularStrength = 1.f;
    { // Load metallic & roughness
        material.metallic(0.f);
        material.roughness(1.f);

        if (legacyShading)
        {
            aiGetMaterialFloat(mat, AI_MATKEY_SHININESS, &legacyExponent);
            aiGetMaterialFloat(mat, AI_MATKEY_SHININESS_STRENGTH, &legacySpecularStrength);
            if (format == GeometryFormat::ASE)
            {
                legacyExponent = LegacyMaterial::AseShininessToExponent(legacyExponent);
            }
            material.roughness(LegacyMaterial::Roughness(material.specular() * legacySpecularStrength, legacyExponent));
        }
        else
        {
            F32 roughness = 0.f, metallic = 0.f;
            if (AI_SUCCESS == aiGetMaterialFloat(mat, AI_MATKEY_METALLIC_FACTOR, &metallic)) {
                material.metallic(metallic);
            }
            if (AI_SUCCESS == aiGetMaterialFloat(mat, AI_MATKEY_ROUGHNESS_FACTOR, &roughness)) {
                material.roughness(roughness);
            }
        }
    }
    { // Load specular & glossiness factors
        Import::MaterialData::SpecularGlossiness specGloss = {1.f, 1.f};
        aiGetMaterialFloat(mat, AI_MATKEY_SPECULAR_FACTOR, &specGloss.x);
        aiGetMaterialFloat(mat, AI_MATKEY_GLOSSINESS_FACTOR, &specGloss.y);
        material.specGloss(specGloss);
    }
    // KHR_materials_specular and KHR_materials_ior. Assimp reports the extension's colour as the specular colour, which
    // only a metallic-roughness glTF material reads this way. Every value is kept as authored: the F0 formula clamps.
    const bool isGLTFMetallicRoughness = isGLTFMaterial && material.shadingMode() == ShadingMode::PBR_MR;
    if (isGLTFMetallicRoughness)
    {
        aiColor4D specularColour;
        if (AI_SUCCESS == aiGetMaterialColor(mat, AI_MATKEY_COLOR_SPECULAR, &specularColour))
        {
            material.dielectricSpecularColour({ specularColour.r, specularColour.g, specularColour.b });
        }
        F32 specularFactor = 1.f;
        if (AI_SUCCESS == aiGetMaterialFloat(mat, AI_MATKEY_SPECULAR_FACTOR, &specularFactor))
        {
            material.dielectricSpecularFactor(specularFactor);
        }
        F32 ior = 1.5f;
        if (AI_SUCCESS == aiGetMaterialFloat(mat, AI_MATKEY_REFRACTI, &ior))
        {
            material.ior(ior);
        }
    }
    { // Other material properties
        I32 twoSided = 0;
        aiGetMaterialInteger(mat, AI_MATKEY_TWOSIDED, &twoSided);
        material.doubleSided(twoSided != 0);
    }

    aiString tName;
    aiTextureMapping mapping = aiTextureMapping_OTHER;
    U32 uvInd = 0;
    F32 blend = 0.0f;
    aiTextureOp op = aiTextureOp_Multiply;
    aiTextureMapMode mode[3] = { _aiTextureMapMode_Force32Bit,
                                 _aiTextureMapMode_Force32Bit,
                                 _aiTextureMapMode_Force32Bit };

    aiTextureType lastType = aiTextureType_NONE;
    U32 lastIndex = 0u;

    // Record missed higher-priority probes first, then the selected path (or every miss when none resolve),
    // so creating a preferred name later invalidates the cook key
    const auto recordTextureDependencies = [sourceDependencies, &textureSearch]( const vector<ResourcePath>& missedProbes, const ResourcePath& selected, const bool found, const U64* selectedHash = nullptr )
    {
        if ( sourceDependencies == nullptr )
        {
            return;
        }

        // A failed write records no path whose change could invalidate the cook, so a later import must retry it
        if ( textureSearch._embeddedWriteFailed )
        {
            sourceDependencies->_sourceHash = 0u;
        }

        for ( const ResourcePath& missed : missedProbes )
        {
            RecordOptionalDependency( *sourceDependencies, missed, false );
        }
        if ( found )
        {
            RecordOptionalDependency( *sourceDependencies, selected, true, selectedHash );
        }
    };

    const auto loadTexture = [&](const TextureSlot usage, TextureOperation texOp, const aiString& name, aiTextureMapMode* wrapMode, const bool srgb = false)
    {
        DIVIDE_ASSERT(name.length > 0);

        ResourcePath filePath;
        string fileName;
        vector<ResourcePath> missedProbes;
        const bool found = FindTextureFile(source, textureSearch, std::string_view{ name.C_Str(), name.length }, filePath, fileName, &missedProbes);
        recordTextureDependencies( missedProbes, filePath / fileName, found );
        if (!found)
        {
            Console::warnfn(LOCALE_STR("MATERIAL_TEXTURE_NOT_FOUND"), materialName.c_str(), name.C_Str());
        }

        if (found)
        {
            Import::TextureEntry& texture = material._textures[to_base(usage)];
            // Each axis on its own: aiMaterial::GetTexture fills U and V only, so W is never set for a 2D texture
            TextureWrap wrap = TextureWrap::REPEAT;
            if (detail::WrapModeFromAssimp(wrapMode[0], wrap))
            {
                texture.wrapU(wrap);
            }
            if (detail::WrapModeFromAssimp(wrapMode[1], wrap))
            {
                texture.wrapV(wrap);
            }
            if (detail::WrapModeFromAssimp(wrapMode[2], wrap))
            {
                texture.wrapW(wrap);
            }

            texture.textureName(fileName);
            texture.texturePath(filePath);
            texture.operation(texOp);
            texture.srgb(srgb);
            texture.isNormalMap(usage == TextureSlot::NORMALMAP);
            texture.alphaForTransparency(usage == TextureSlot::UNIT0 ||
                                         usage == TextureSlot::UNIT1 ||
                                         usage == TextureSlot::OPACITY);
            texture.uvSet(to_U8(std::min(uvInd, to_U32(U8_MAX))));

            aiUVTransform uvTransform{};
            if (AI_SUCCESS == mat->Get(_AI_MATKEY_UVTRANSFORM_BASE, to_U32(lastType), lastIndex, uvTransform))
            {
                const float2 translation{ uvTransform.mTranslation.x, uvTransform.mTranslation.y };
                const float2 scaling{ uvTransform.mScaling.x, uvTransform.mScaling.y };
                UVTransform transform{};
                if (isGLTFMaterial)
                {
                    transform = UVTransformFromAssimpGLTF(translation, scaling, uvTransform.mRotation);
                }
                else if (!UVTransformFromAssimp(translation, scaling, uvTransform.mRotation, texture.wrapU(), texture.wrapV(), transform))
                {
                    Console::warnfn(LOCALE_STR("MATERIAL_TEXTURE_UV_TRANSFORM_SHEAR"), materialName.c_str(), name.C_Str());
                }
                texture.uvTransform(transform);
            }

            material._textures[to_base(usage)] = texture;
        }
        return found;
    };

    // GetTexture leaves the operation, UV index and any axis the material does not state untouched, so reset them for every lookup
    const auto getTexture = [&](const aiTextureType type, const U32 index) -> bool
    {
        op = aiTextureOp_Multiply;
        std::fill_n(mode, 3, _aiTextureMapMode_Force32Bit);
        uvInd = 0u;
        lastType = type;
        lastIndex = index;
        return AI_SUCCESS == mat->GetTexture(type, index, &tName, &mapping, &uvInd, &blend, &op, mode);
    };

    // ------------------------------- Part 2: PBR or legacy material textures -------------------------------------
    { // Albedo map
        if (getTexture(aiTextureType_BASE_COLOR, 0) ||
            getTexture(aiTextureType_DIFFUSE, 0)) 
        {
            if (tName.length > 0) {
                // The first texture operation defines how we should mix the diffuse colour with the texture itself
                loadTexture(TextureSlot::UNIT0, detail::AssimpTextureOperation(op), tName, mode, true);
            } else {
                Console::errorfn(LOCALE_STR("MATERIAL_NO_NAME_TEXTURE"), materialName.c_str(), "0");
            }
        }
    }
    { // Detail map
        if (getTexture(aiTextureType_BASE_COLOR, 1) ||
            getTexture(aiTextureType_DIFFUSE, 1)) 
        {
            if (tName.length > 0) {
                // The second operation is how we mix the albedo generated from the diffuse and Tex0 with this texture
                loadTexture(TextureSlot::UNIT1, detail::AssimpTextureOperation(op), tName, mode, true);
            } else {
                Console::errorfn(LOCALE_STR("MATERIAL_NO_NAME_TEXTURE"), materialName.c_str(), "UNIT1");
            }
        }
    }
    { // Validation
        if (getTexture(aiTextureType_BASE_COLOR, 2) ||
            getTexture(aiTextureType_DIFFUSE, 2)) {
            Console::errorfn(LOCALE_STR("MATERIAL_EXTRA_DIFFUSE"), materialName.c_str());
        }
    }
    const auto loadReliefMap = [&getTexture, &loadTexture, &tName, &op, &mode, &materialName]( const aiTextureType type,
                                                                                               const TextureSlot slot )
    {
        if ( !getTexture( type, 0 ) )
        {
            return false;
        }
        if ( tName.length == 0 )
        {
            const char* label = slot == TextureSlot::NORMALMAP ? "NORMALMAP" : "HEIGHTMAP";
            Console::errorfn( LOCALE_STR( "MATERIAL_NO_NAME_TEXTURE" ), materialName.c_str(), label );
        }
        else if ( loadTexture( slot, detail::AssimpTextureOperation( op ), tName, mode ) )
        {
            return true;
        }
        if ( slot == TextureSlot::HEIGHTMAP )
        {
            RenderSmokeTest::RecordMissingHeightImport();
        }
        return false;
    };

    // OBJ map_bump is exposed as HEIGHT. A missing normal file must not
    // turn that fallback normal into displacement.
    const bool hasNormal = loadReliefMap( aiTextureType_NORMAL_CAMERA, TextureSlot::NORMALMAP ) ||
                           loadReliefMap( aiTextureType_NORMALS, TextureSlot::NORMALMAP );
    const bool heightIsNormal = convertHeightToBumpMap && !hasNormal;
    if ( hasNormal || ( heightIsNormal && loadReliefMap( aiTextureType_HEIGHT, TextureSlot::NORMALMAP ) ) )
    {
        material.bumpMethod( BumpMethod::NORMAL );
    }
    if ( loadReliefMap( aiTextureType_DISPLACEMENT, TextureSlot::HEIGHTMAP ) ||
         ( !heightIsNormal && loadReliefMap( aiTextureType_HEIGHT, TextureSlot::HEIGHTMAP ) ) )
    {
        material.bumpMethod( BumpMethod::PARALLAX_OCCLUSION );
    }
    { // Opacity map
        if (getTexture(aiTextureType_OPACITY, 0)) {
            if (tName.length > 0) {
                loadTexture(TextureSlot::OPACITY, detail::AssimpTextureOperation(op), tName, mode);
            } else {
                Console::errorfn(LOCALE_STR("MATERIAL_NO_NAME_TEXTURE"), materialName.c_str(), "OPACITY");
            }
        }
    }
    // A metallic-roughness glTF material's specular slot 0 is the KHR_materials_specular strength texture, not a specular map
    if (!isGLTFMetallicRoughness)
    { // Specular map. Only specular-glossiness shading binds it: RGB is F0 (sRGB), alpha is glossiness
        if (getTexture(aiTextureType_SPECULAR, 0))
        {
            if (tName.length == 0)
            {
                Console::errorfn(LOCALE_STR("MATERIAL_NO_NAME_TEXTURE"), materialName.c_str(), "SPECULAR");
            }
            else if (material.shadingMode() == ShadingMode::PBR_SG)
            {
                loadTexture(TextureSlot::SPECULAR, detail::AssimpTextureOperation(op), tName, mode, true);
            }
            else if (!legacyShading)
            {
                Console::warnfn(LOCALE_STR("MATERIAL_TEXTURE_NOT_SUPPORTED"), materialName.c_str(), "SPECULAR");
            }
            else
            {
                ResourcePath specularPath;
                string specularFile;
                vector<ResourcePath> specularMisses;
                FColour3 specularAverage;
                const bool specularFound = FindTextureFile(source, textureSearch, std::string_view{ tName.C_Str(), tName.length }, specularPath, specularFile, &specularMisses);
                // The averaged map shapes the cooked roughness, so hash and average one snapshot of it
                string specularBytes;
                const bool specularRead = specularFound && readFile(specularPath, specularFile, FileType::BINARY, specularBytes) == FileError::NONE;
                const U64 specularHash = specularRead ? SourceIndex::HashBytes(reinterpret_cast<const U8*>(specularBytes.data()), specularBytes.size()) : 0u;
                recordTextureDependencies(specularMisses, specularPath / specularFile, specularFound, &specularHash);
                if (specularRead && ImageTools::AverageColour(reinterpret_cast<const U8*>(specularBytes.data()), specularBytes.size(), specularAverage))
                {
                    // Blinn-Phong scaled the highlight by this map, so its mean scales the intensity that peak matching widens
                    material.roughness(LegacyMaterial::Roughness(material.specular() * specularAverage * legacySpecularStrength, legacyExponent));
                }
                else
                {
                    Console::warnfn(LOCALE_STR("MATERIAL_LEGACY_SPECULAR_MAP_UNREADABLE"), materialName.c_str(), tName.C_Str());
                }
            }
        }
    }

    { // Emissive map
        if (getTexture(aiTextureType_EMISSIVE, 0) ||
            getTexture(aiTextureType_EMISSION_COLOR, 0)) {
            if (tName.length > 0) {
                loadTexture(TextureSlot::EMISSIVE, detail::AssimpTextureOperation(op), tName, mode, true);
            } else {
                Console::errorfn(LOCALE_STR("MATERIAL_NO_NAME_TEXTURE"), materialName.c_str(), "EMISSIVE");
            }
        }

        // KHR_materials_emissive_strength. Read for glTF only: the classic FBX importer already multiplies its factor into the colour.
        F32 emissiveStrength = 1.f;
        if (!isGLTFMaterial || AI_SUCCESS != aiGetMaterialFloat(mat, AI_MATKEY_EMISSIVE_INTENSITY, &emissiveStrength))
        {
            emissiveStrength = 1.f;
        }

        const Import::TextureEntry& emissiveTexture = material._textures[to_base(TextureSlot::EMISSIVE)];
        const bool hasEmissiveTexture = !emissiveTexture.textureName().empty() && emissiveTexture.operation() != TextureOperation::NONE;
        material.emissive(Import::EmissiveFactor(material.emissive(), emissiveStrength, hasEmissiveTexture, isGLTFMaterial));
    }
    if (getTexture(AI_MATKEY_GLTF_PBRMETALLICROUGHNESS_METALLICROUGHNESS_TEXTURE)) {
        if (tName.length > 0) {
            loadTexture(TextureSlot::METALNESS, detail::AssimpTextureOperation(op), tName, mode);
        } else {
            Console::errorfn(LOCALE_STR("MATERIAL_NO_NAME_TEXTURE"), materialName.c_str(), "METALLIC_ROUGHNESS");
        }
    } else {
        if (getTexture(aiTextureType_METALNESS, 0)) {
            if (tName.length > 0) {
                loadTexture(TextureSlot::METALNESS, detail::AssimpTextureOperation(op), tName, mode);
            } else {
                Console::errorfn(LOCALE_STR("MATERIAL_NO_NAME_TEXTURE"), materialName.c_str(), "METALNESS");
            }
        }
        if (getTexture(aiTextureType_DIFFUSE_ROUGHNESS, 0)) {
            if (tName.length > 0) {
                loadTexture(TextureSlot::ROUGHNESS, detail::AssimpTextureOperation(op), tName, mode);
            } else {
                Console::errorfn(LOCALE_STR("MATERIAL_NO_NAME_TEXTURE"), materialName.c_str(), "ROUGHNESS");
            }
        }
    }
    {
        // Assimp publishes a glTF occlusion texture as a lightmap. Other formats use that slot for real lightmaps.
        if (getTexture(aiTextureType_AMBIENT_OCCLUSION, 0) ||
            (isGLTFMaterial && getTexture(aiTextureType_LIGHTMAP, 0)))
        {
            if (tName.length > 0) {
                loadTexture(TextureSlot::OCCLUSION, detail::AssimpTextureOperation(op), tName, mode);
            } else {
                Console::errorfn(LOCALE_STR("MATERIAL_NO_NAME_TEXTURE"), materialName.c_str(), "OCCLUSION");
            }
        }
    }
    if (isGLTFMaterial)
    {
        // Assimp files a glTF texture's sampler, scale and strength under the texture type it published the texture as.
        constexpr std::array<std::pair<TextureSlot, aiTextureType>, 8> gltfTextureTypes
        {{
            { TextureSlot::UNIT0,     aiTextureType_BASE_COLOR },
            { TextureSlot::UNIT0,     aiTextureType_DIFFUSE },
            { TextureSlot::SPECULAR,  aiTextureType_SPECULAR },  // KHR_materials_pbrSpecularGlossiness
            { TextureSlot::NORMALMAP, aiTextureType_NORMALS },
            { TextureSlot::EMISSIVE,  aiTextureType_EMISSIVE },
            { TextureSlot::METALNESS, aiTextureType_GLTF_METALLIC_ROUGHNESS },
            { TextureSlot::OCCLUSION, aiTextureType_AMBIENT_OCCLUSION },
            { TextureSlot::OCCLUSION, aiTextureType_LIGHTMAP }
        }};

        for (const auto& [slot, type] : gltfTextureTypes)
        {
            Import::TextureEntry& texture = material._textures[to_base(slot)];
            if (texture.textureName().empty())
            {
                continue;
            }

            I32 glFilter = 0;
            TextureFilter filter = texture.minFilter();
            TextureMipSampling mipSampling = texture.mipSampling();
            if (AI_SUCCESS == mat->Get(AI_MATKEY_GLTF_MAPPINGFILTER_MIN(type, 0), glFilter) && Import::GLTFMinFilter(glFilter, filter, mipSampling))
            {
                texture.minFilter(filter);
                texture.mipSampling(mipSampling);
            }
            filter = texture.magFilter();
            if (AI_SUCCESS == mat->Get(AI_MATKEY_GLTF_MAPPINGFILTER_MAG(type, 0), glFilter) && Import::GLTFMagFilter(glFilter, filter))
            {
                texture.magFilter(filter);
            }
        }

        F32 factor = 1.f;
        if (AI_SUCCESS == mat->Get(AI_MATKEY_GLTF_TEXTURE_SCALE(aiTextureType_NORMALS, 0), factor))
        {
            material.normalScale(factor);
        }
        factor = 1.f;
        if (AI_SUCCESS == mat->Get(AI_MATKEY_GLTF_TEXTURE_STRENGTH(aiTextureType_AMBIENT_OCCLUSION, 0), factor) ||
            AI_SUCCESS == mat->Get(AI_MATKEY_GLTF_TEXTURE_STRENGTH(aiTextureType_LIGHTMAP, 0), factor))
        {
            material.occlusionStrength(factor);
        }
    }
    if (getTexture(aiTextureType_SHEEN, 0)) {
        if (tName.length > 0) {
            Console::warnfn(LOCALE_STR("MATERIAL_TEXTURE_NOT_SUPPORTED"), materialName.c_str(), "SHEEN");
        }
    }
    if (getTexture(aiTextureType_CLEARCOAT, 0)) {
        if (tName.length > 0) {
            Console::warnfn(LOCALE_STR("MATERIAL_TEXTURE_NOT_SUPPORTED"), materialName.c_str(), "CLEARCOAT");
        }
    }
    if (getTexture(aiTextureType_TRANSMISSION, 0)) {
        if (tName.length > 0) {
            Console::warnfn(LOCALE_STR("MATERIAL_TEXTURE_NOT_SUPPORTED"), materialName.c_str(), "TRANSMISSION");
        }
    }
    if (getTexture(aiTextureType_UNKNOWN, 0)) {
        if (tName.length > 0) {
            Console::warnfn(LOCALE_STR("MATERIAL_TEXTURE_NOT_SUPPORTED"), materialName.c_str(), "UNKNOWN");
        }
    }
}
}; //namespace detail
}; //namespace DVDConverter
}; //namespace Divide
