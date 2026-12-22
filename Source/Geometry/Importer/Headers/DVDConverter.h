/*
   Copyright (c) 2018-2026 DIVIDE-Studio
   Copyright (c) 2009 Ionut Cava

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

/*
Copyright (c) 2006-2012 assimp team
All rights reserved.

Redistribution and use in source and binary forms, with or without modification,
are permitted provided that the following conditions are met:

    Redistributions of source code must retain the above copyright notice, this
list of conditions and the following disclaimer.
    Redistributions in binary form must reproduce the above copyright notice,
this list of conditions and the following disclaimer in the documentation and/or
other materials provided with the distribution.
    Neither the name of the assimp team nor the names of its contributors may be
used to endorse or promote products derived from this software without specific
prior written permission.

THIS SOFTWARE IS PROVIDED BY THE COPYRIGHT HOLDERS AND CONTRIBUTORS "AS IS" AND
ANY EXPRESS OR IMPLIED WARRANTIES,
INCLUDING, BUT NOT LIMITED TO, THE IMPLIED WARRANTIES OF MERCHANTABILITY AND
FITNESS FOR A PARTICULAR PURPOSE ARE
DISCLAIMED. IN NO EVENT SHALL THE COPYRIGHT OWNER OR CONTRIBUTORS BE LIABLE FOR
ANY DIRECT, INDIRECT, INCIDENTAL,SPECIAL,
EXEMPLARY, OR CONSEQUENTIAL DAMAGES (INCLUDING, BUT NOT LIMITED TO, PROCUREMENT
OF SUBSTITUTE GOODS OR SERVICES; LOSS
OF USE, DATA, OR PROFITS; OR BUSINESS INTERRUPTION) HOWEVER CAUSED AND ON ANY
THEORY OF LIABILITY, WHETHER IN CONTRACT,
STRICT LIABILITY, OR TORT (INCLUDING NEGLIGENCE OR OTHERWISE) ARISING IN ANY WAY
OUT OF THE USE OF THIS SOFTWARE, EVEN IF
ADVISED OF THE POSSIBILITY OF SUCH DAMAGE.
*/

#pragma once
#ifndef DVD_FORMAT_CONVERTER_H_
#define DVD_FORMAT_CONVERTER_H_

#include "Geometry/Material/Headers/Material.h"
#include "Platform/Video/GLIM/Declarations.h"
#include "Geometry/Shapes/Headers/Mesh.h"
#include <assimp/matrix4x4.h>

struct aiNode;
struct aiMesh;
struct aiScene;
struct aiMaterial;

namespace Assimp
{
    class Importer;
}

namespace Divide {
    enum class GeometryFormat : U8;

    namespace Import {
        struct NodeData;
        struct ImportData;
        struct SubMeshData;
        struct SubMeshVertex;
        struct MaterialData;
    };

class SubMesh;
class VertexBuffer;
class PlatformContext;
class Bone;

namespace DVDConverter {
    void OnStartup(const PlatformContext& context);
    void OnShutdown();

    [[nodiscard]] U32 PopulateNodeData(aiNode* node, MeshNodeData& target, const aiMatrix4x4& axisCorrectionBasis);
    [[nodiscard]] bool Load(PlatformContext& context, Import::ImportData& target);
    /// Applies the importer settings Load uses and returns its post-processing steps, so tests import the same way.
    /// The normals step is not included: Load picks flat or smooth normals after reading the file (detail::UseFlatNormals).
    [[nodiscard]] U32 ConfigureImporter(Assimp::Importer& importer);
    [[nodiscard]] bool NormalizeScene(const aiScene& scene, const float3& rotationDegrees, F32 scale);

#if defined(ENABLE_UNIT_TESTING)
    /// Test-only helpers for Assimp source-hash reopen races.
    namespace TestHooks
    {
        using DiskRewrite = std::function<void()>;
        /// After Assimp ReadFile in Load, rewrite+reopen a recorded path through RecordingIOSystem.
        void SetPostImportReopenRewrite( string pathNeedle, DiskRewrite rewrite );
        void ClearPostImportReopenRewrite() noexcept;
        /// Open `relativeFile` twice through RecordingIOSystem with `rewrite` between opens; returns combinedHash().
        [[nodiscard]] U64 HashAfterForcedReopen( const ResourcePath& modelDirectory,
                                                 const char* relativeFile,
                                                 DiskRewrite rewrite,
                                                 vector<string>& filesOut );
    }
#endif

    namespace detail{
        enum class BoneBindingStatus : U8
        {
            REGISTERED,
            REUSED,
            CONFLICT,
            LIMIT_EXCEEDED
        };

        [[nodiscard]] BoneBindingStatus RegisterBoneBinding( Bone& bone, const mat4<F32>& offset,
                                                             U16& nextBoneIndex ) noexcept;

        /// True when any bound bone scales, shears or mirrors its vertices in the bind pose. Dual quaternions hold only a rotation and a translation.
        [[nodiscard]] bool BindPoseNeedsMatrixSkinning( const Bone& bone, const mat4<F32>& parentTransform = MAT4_IDENTITY ) noexcept;

        /// Points a texture at the first UV set when the mesh lacks the set it samples or the engine does not support it
        void ResolveUVSets(const aiMesh* source, Import::MaterialData& material);

        /// Fills missing tangents from the given UV set after applying the normal texture's UV transform.
        /// Authored tangents are left untouched by the caller. May append split vertices and rewrite indices when
        /// adjacent faces need opposite handedness on a shared corner. A split vertex copies the corner, skin weights
        /// included, so the caller must skin the vertices first.
        void GenerateTangents( vector<Import::SubMeshVertex>& vertices,
                               vector<U32>& indices,
                               U8 uvSet,
                               const UVTransform& normalTransform );

        void LoadSubMeshGeometry(const aiMesh* source, 
                                 Import::SubMeshData& subMeshData,
                                 Import::ImportData& target);

        // Welds and reorders the input geometry into LoD 0, then generates up to Import::MAX_LOD_LEVELS - 1 simplified levels sharing the same vertices
        void OptimiseSubMeshGeometry(vector<U32>& indices,
                                     vector<Import::SubMeshVertex>& vertices,
                                     Import::SubMeshData& subMeshData);

        /// Where the textures of one model are looked up during an import
        struct TextureSearch
        {
            ResourcePath _modelDirectory;    ///< Folder that holds the model file
            ResourcePath _textureFolderName; ///< Name of that folder, looked up under the textures location
            ResourcePath _embeddedDirectory; ///< Images stored inside the model file are written here
            vector<U8> _embeddedWritten;     ///< One flag per embedded image, set once this import wrote it
            bool _embeddedWriteFailed{ false }; ///< An embedded image could not be written, so the import must not be cached
        };

        /// The unit vector along source, or the fallback when source has no usable length. Normals and tangents are stored
        /// signed-normalised, so every component has to stay in [-1, 1].
        [[nodiscard]] float3 UnitOrFallback( const float3& source, const float3& fallback ) noexcept;

        /// Tangent stored for a tangent-less submesh in a mesh that has tangents: the axis the vertex shader derives from its
        /// default +X tangent for this normal as it decodes. No packed value decodes exactly along +X, so a fixed filler would
        /// collapse onto the normal and hit the shader's fallback axis where the default does not.
        [[nodiscard]] float3 DefaultTangentFor( const float3& normal ) noexcept;

        /// -1 when the bitangent is the mirror of normal x tangent (the w of a glTF tangent), 1 otherwise
        [[nodiscard]] F32 TangentHandedness( const float3& normal, const float3& tangent, const float3& bitangent ) noexcept;

        /// glTF: a primitive without normals is flat shaded. Assimp's flat-normal step splits vertices without copying
        /// their bone weights, so a scene with a skinned primitive that lacks normals keeps smooth normals.
        [[nodiscard]] bool UseFlatNormals( const aiScene& scene, bool isGLTF ) noexcept;

        /// Where the images stored inside a model file are written: the model's file name plus a hash of its path under
        /// the models location, so two models with the same file name do not share a folder and the path stays short.
        [[nodiscard]] ResourcePath EmbeddedImageDirectory( std::string_view modelName, std::string_view modelFileName );

        /// Replaces every valid %XX escape of a URI with the byte it names
        [[nodiscard]] string DecodeURI(std::string_view uri);

        /// File extension, without the dot, for an image stored inside a model file. Empty when the format is not recognised.
        [[nodiscard]] string EmbeddedImageExtension(std::string_view formatHint, std::span<const Byte> data);

        /// Maps an aiTextureMapMode value. Returns false, leaving wrapOut unchanged, for a value Assimp did not set.
        [[nodiscard]] bool WrapModeFromAssimp(I32 mapMode, TextureWrap& wrapOut) noexcept;

        /// Finds the file behind a texture reference: an image stored inside the model, a file next to the model,
        /// or a file in the textures location. Returns false when no file exists. missedProbesOut receives every
        /// probed path that did not exist, so creating one later can invalidate a cook that depended on the lookup.
        [[nodiscard]] bool FindTextureFile(const aiScene* source,
                                           TextureSearch& search,
                                           std::string_view authoredName,
                                           ResourcePath& pathOut,
                                           string& nameOut,
                                           vector<ResourcePath>* missedProbesOut = nullptr);

        /// True for the Assimp shading models (aiShadingMode) that are converted to metallic-roughness.
        [[nodiscard]] bool IsLegacyShadingModel(I32 shadingModel) noexcept;
        /// The engine shading mode for an Assimp shading model. False for a model the importer does not know.
        [[nodiscard]] bool AssimpShadingMode(I32 shadingModel, ShadingMode& shadingModeOut) noexcept;

        void LoadSubMeshMaterial(Import::MaterialData& material,
                                 const aiScene* source,
                                 TextureSearch& textureSearch,
                                 U16 materialIndex,
                                 const Str<128>& materialName,
                                 GeometryFormat format,
                                 bool convertHeightToBumpMap,
                                 Import::ImportData* sourceDependencies = nullptr);

        void BuildGeometryBuffers(PlatformContext& context, Import::ImportData& target);
    }; //namespace Detail
}; //namespace DVDConverter

};  // namespace Divide

#endif //DVD_FORMAT_CONVERTER_H_
