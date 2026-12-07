// Copyright (c) 2026 DIVIDE-Studio

#pragma once
#ifndef DVD_BOX_3D_GEOMETRY_H_
#define DVD_BOX_3D_GEOMETRY_H_

namespace Divide::Box3DGeometry
{
    constexpr U8 FACE_COUNT = 6u;
    constexpr U8 VERTICES_PER_FACE = 4u;
    constexpr U8 INDICES_PER_FACE = 6u;

    // Unit cube corners, scaled by the half extent at load time. Each face owns four vertices so it gets a flat normal.
    inline const float3 Vertices[FACE_COUNT * VERTICES_PER_FACE] =
    {
        {-1.0f, -1.0f,  1.0f},
        { 1.0f, -1.0f,  1.0f},
        {-1.0f,  1.0f,  1.0f},
        { 1.0f,  1.0f,  1.0f},

        { 1.0f, -1.0f,  1.0f},
        { 1.0f, -1.0f, -1.0f},
        { 1.0f,  1.0f,  1.0f},
        { 1.0f,  1.0f, -1.0f},

        { 1.0f, -1.0f, -1.0f},
        {-1.0f, -1.0f, -1.0f},
        { 1.0f,  1.0f, -1.0f},
        {-1.0f,  1.0f, -1.0f},

        {-1.0f, -1.0f, -1.0f},
        {-1.0f, -1.0f,  1.0f},
        {-1.0f,  1.0f, -1.0f},
        {-1.0f,  1.0f,  1.0f},

        {-1.0f, -1.0f, -1.0f},
        { 1.0f, -1.0f, -1.0f},
        {-1.0f, -1.0f,  1.0f},
        { 1.0f, -1.0f,  1.0f},

        {-1.0f,  1.0f,  1.0f},
        { 1.0f,  1.0f,  1.0f},
        {-1.0f,  1.0f, -1.0f},
        { 1.0f,  1.0f, -1.0f}
    };

    // Counter-clockwise when the face is seen from outside the box.
    inline const U16 Indices[FACE_COUNT * INDICES_PER_FACE] =
    {
         0,  1,  3,  0,  3,  2,
         4,  5,  7,  4,  7,  6,
         8,  9, 11,  8, 11, 10,
        12, 13, 15, 12, 15, 14,
        16, 17, 19, 16, 19, 18,
        20, 21, 23, 20, 23, 22,
    };

    // One outward normal per face, in the same face order as Vertices.
    inline const float3 FaceNormals[FACE_COUNT] =
    {
        { 0.f,  0.f,  1.f},
        { 1.f,  0.f,  0.f},
        { 0.f,  0.f, -1.f},
        {-1.f,  0.f,  0.f},
        { 0.f, -1.f,  0.f},
        { 0.f,  1.f,  0.f}
    };

    inline const float2 TexCoords[VERTICES_PER_FACE] =
    {
        {0.0f, 0.0f},
        {1.0f, 0.0f},
        {0.0f, 1.0f},
        {1.0f, 1.0f}
    };
} //namespace Divide::Box3DGeometry

#endif //DVD_BOX_3D_GEOMETRY_H_
