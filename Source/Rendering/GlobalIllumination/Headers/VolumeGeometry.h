// Copyright (c) 2026 DIVIDE-Studio

#pragma once
#ifndef DVD_VOLUME_GEOMETRY_H_
#define DVD_VOLUME_GEOMETRY_H_

#include "Core/Math/BoundingVolumes/Headers/OBB.h"

namespace Divide
{
    class SceneGraph;

    /// Copies of the static surfaces that the probes of one lighting volume can see
    struct VolumeGeometrySource
    {
        struct Surface
        {
            mat4<F32> _transform;
            vector<uint3> _triangles;
            ResourcePath _albedoPath;
            ResourcePath _emissionPath;
            Str<256> _albedoName;
            Str<256> _emissionName;
            FColour3 _albedo{ 1.f, 1.f, 1.f };
            FColour3 _emission{ 0.f, 0.f, 0.f };
            U32 _mesh{ 0u };
        };

        OBB _box{};
        vector<vector<float3>> _meshes; ///< Positions shared by surfaces
        vector<Surface> _surfaces;
    };

    /// The simplified world of one volume, in the layout that giField.cmn reads
    struct VolumeGeometry
    {
        vector<U32> _words;
        U32 _triangleCount{ 0u };
        U32 _surfaceCount{ 0u };
        U32 _emitterCount{ 0u };
        U32 _sourceTriangleCount{ 0u };
    };

    struct VolumeGeometryState
    {
        /// Changes when a surface near the box moves, appears, disappears or gets another material
        U64 _fingerprint{ 0u };
        /// Some meshes are not ready yet
        bool _loading{ false };
    };

    [[nodiscard]] VolumeGeometryState InspectVolumeGeometry( const SceneGraph& graph, const OBB& box );
    [[nodiscard]] VolumeGeometrySource CopyVolumeGeometry( const SceneGraph& graph, const OBB& box );
    /// Slow. Returns early with incomplete data if cancelled.
    [[nodiscard]] VolumeGeometry SimplifyVolumeGeometry( const VolumeGeometrySource& source, const std::atomic_bool& cancelled );
} // namespace Divide

#endif //DVD_VOLUME_GEOMETRY_H_
