/*
   Copyright (c) 2018 DIVIDE-Studio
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

// Copyright (c) 2009-2010 Mikko Mononen memon@inside.org
//
// This software is provided 'as-is', without any express or implied
// warranty.  In no event will the authors be held liable for any damages
// arising from the use of this software.
// Permission is granted to anyone to use this software for any purpose,
// including commercial applications, and to alter it and redistribute it
// freely, subject to the following restrictions:
// 1. The origin of this software must not be misrepresented; you must not
//    claim that you wrote the original software. If you use this software
//    in a product, an acknowledgment in the product documentation would be
//    appreciated but is not required.
// 2. Altered source versions must be plainly marked as such, and must not be
//    misrepresented as being the original software.
// 3. This notice may not be removed or altered from any source distribution.
//
// Changes, Additions and Refactoring : Copyright (c) 2010-2011 Lethal Concept,
// LLC
// Changes, Additions and Refactoring Author: Simon Wittenberg (MD)
// The above license is fully inherited.

#pragma once
#ifndef DVD_NAVIGATION_MESH_LOADER_H_
#define DVD_NAVIGATION_MESH_LOADER_H_

#include "NavMeshConfig.h"
#include "Core/Math/BoundingVolumes/Headers/BoundingBox.h"
#include "Graphs/Headers/SceneNode.h"
#include "Platform/Video/Buffers/VertexBuffer/Headers/VertexBuffer.h"

namespace Divide {
namespace AI {
namespace Navigation {

// This struct contains the vertices and triangles in recast coords
class NavModelData {
    friend class NavigationMesh;

   public:
       NavModelData() = default;

    void clear()
    {
        _valid = false;

        _vertexCount = _triangleCount = 0;
        _vertexCapacity = _vertexCount = 0;
        _triangleCapacity = _triangleCount = 0;
        _vertices.clear();
        _triangles.clear();
        _normals.clear();
        _triangleAreaType.clear();
        _blockedVolumes.clear();
        name("");
    }

    [[nodiscard]] const F32* getVerts()     const noexcept { return _vertices.empty() ? nullptr : _vertices.data(); }
    [[nodiscard]] const F32* getNormals()    const noexcept { return _normals.empty() ? nullptr : _normals.data(); }
    [[nodiscard]] const I32* getTris()      const noexcept { return _triangles.empty() ? nullptr : _triangles.data(); }
    [[nodiscard]]       U32  getVertCount() const noexcept { return _vertexCount; }
    [[nodiscard]]       U32  getTriCount()  const noexcept { return _triangleCount; }

    [[nodiscard]] vector<SamplePolyAreas>& getAreaTypes() noexcept { return _triangleAreaType; }
    [[nodiscard]] const vector<SamplePolyAreas>& getAreaTypes() const noexcept { return _triangleAreaType; }

    vector<F32> _vertices;
    vector<F32> _normals;
    vector<I32> _triangles;
    vector<BoundingBox> _blockedVolumes; ///< ground inside these is not walkable

    U32 _vertexCapacity = 0u;
    U32 _vertexCount = 0u;
    U32 _triangleCount = 0u;
    U32 _triangleCapacity = 0u;

    PROPERTY_RW(Str<256>, name, "");
    PROPERTY_R_IW(bool, valid, false);

   private:
    vector<SamplePolyAreas> _triangleAreaType;
};

namespace NavigationMeshLoader {
enum class MeshDetailLevel : U8 {
    MAXIMUM = 0,
    BOUNDINGBOX = 1
};

/// Value-owned snapshot of one scene node's navigation geometry captured on the caller thread.
struct NavGeometryEntry {
    U64 _nodePathHash = 0u;
    MeshDetailLevel _detailLevel = MeshDetailLevel::MAXIMUM;
    SamplePolyAreas _areaType = SamplePolyAreas::SAMPLE_AREA_OBSTACLE;
    mat4<F32> _worldMatrix = MAT4_IDENTITY;
    std::array<float3, 8> _boxPoints = {}; ///< for water at any detail level, its volume
    vector<float3> _positions;
    vector<uint3> _triangles;
};

/// Self-contained scene geometry snapshot safe to transform and rasterize on a worker without touching SceneGraphNode pointers.
struct NavSceneSnapshot {
    vector<NavGeometryEntry> _entries;

    void sortByNodePath();

    void clear()
    {
        _entries.clear();
    }

    [[nodiscard]] bool empty() const noexcept
    {
        return _entries.empty();
    }
};

/// Load the input geometry from file (Wavefront OBJ format) and save it in 'outData'
[[nodiscard]] bool LoadMeshFile(NavModelData& outData, const ResourcePath& filePath, const char* fileName);
/// Save the navigation input geometry in Wavefront OBJ format
[[nodiscard]] bool SaveMeshFile(const NavModelData& inData, const ResourcePath& filePath, const char* filename);
/// Merge the data from two navigation geometry sources
[[nodiscard]] NavModelData MergeModels(NavModelData& a, NavModelData& b, bool delOriginals = false);
/// Captures a value-owned snapshot of scene geometry under sgn without fanning out into Parallel_For.
/// Must be called from the main thread (or outside concurrent transform/bounds/scene-graph updates).
[[nodiscard]] bool CaptureSceneSnapshot(const BoundingBox& box, NavSceneSnapshot& outSnapshot, SceneGraphNode* sgn);
/// Transforms a captured NavSceneSnapshot into NavModelData with no scene-graph locks held.
/// Water blocks the ground deeper than wadingDepth, in metres. Only its full geometry adds a surface.
[[nodiscard]] bool BuildModelData( const NavSceneSnapshot& snapshot,
                                   NavModelData& outData,
                                   F32 wadingDepth,
                                   TaskPool* pool = nullptr );
/// Captures scene geometry under sgn and transforms it into outData.
[[nodiscard]] bool Parse( const BoundingBox& box, NavModelData& outData, SceneGraphNode* sgn, F32 wadingDepth );

void AddVertex(NavModelData* modelData, const float3& vertex);

/// Appends transformed vertices and their (in-range) triangles in input order. Returns false and adds nothing if there is no usable geometry.
/// With a pool of at least two workers, inputs above Config::Navigation::PARALLEL_GEOMETRY_VERTEX_THRESHOLD vertices are processed on it;
/// the result is identical to the serial path.
[[nodiscard]] bool AddTransformedGeometry(NavModelData& outData,
                                          const mat4<F32>& transform,
                                          const vector<VertexBuffer::Vertex>& vertices,
                                          const vector<uint3>& triangles,
                                          SamplePolyAreas areaType,
                                          TaskPool* pool = nullptr);

void AddTriangle(NavModelData* modelData, const uint3& triangleIndices,
                 U32 triangleIndexOffset = 0,
                 const SamplePolyAreas& areaType = SamplePolyAreas::SAMPLE_POLYAREA_GROUND);

[[nodiscard]] char* ParseRow(char* buf, const char* const bufEnd, char* row, I32 len) noexcept;

[[nodiscard]] I32 ParseFace(char* row, I32* data, I32 n, I32 vcnt) noexcept;
}
}  // namespace Navigation
}  // namespace AI
}  // namespace Divide

#endif //DVD_NAVIGATION_MESH_LOADER_H_
