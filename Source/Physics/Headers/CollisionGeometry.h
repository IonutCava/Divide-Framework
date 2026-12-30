// Copyright (c) 2026 DIVIDE-Studio

#pragma once
#ifndef DVD_PHYSICS_COLLISION_GEOMETRY_H_
#define DVD_PHYSICS_COLLISION_GEOMETRY_H_

#include "Core/Math/BoundingVolumes/Headers/BoundingBox.h"
#include "Platform/Video/Buffers/VertexBuffer/Headers/VertexBuffer.h"

namespace Divide
{
    struct PhysicsFluidSettings;

    enum class CollisionShape : U8
    {
        NONE = 0,
        SPHERE,       ///< Uses _bounds
        BOX,          ///< Uses _bounds
        MESH,         ///< Uses _vertices, _indices and the index range
        HEIGHTFIELD,  ///< Uses _vertices, _gridSize and _revision
        FLUID_VOLUME, ///< Uses _fluid
        COUNT
    };

    /// What a scene node offers the physics backend. The pointers are valid until the node changes or unloads,
    /// and stay null while a mesh or heightfield has no usable data.
    struct CollisionGeometry
    {
        BoundingBox _bounds{}; ///< In the node's space
        const vector<VertexBuffer::Vertex>* _vertices = nullptr;
        const vector<U32>* _indices                   = nullptr;
        const PhysicsFluidSettings* _fluid            = nullptr;
        size_t _indexOffset                           = 0u;
        size_t _indexCount                            = 0u;
        U64 _revision                                 = 0u; ///< Changes with the data
        vec2<U16> _gridSize{};
        CollisionShape _shape                         = CollisionShape::NONE;
    };
} // namespace Divide

#endif //DVD_PHYSICS_COLLISION_GEOMETRY_H_
