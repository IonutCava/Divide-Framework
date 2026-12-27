// Copyright (c) 2026 DIVIDE-Studio

#pragma once
#ifndef DVD_QUAD_3D_GEOMETRY_H_
#define DVD_QUAD_3D_GEOMETRY_H_

namespace Divide
{
    namespace XML
    {
        class Node;
    }

    namespace Quad3DGeometry
    {
        struct Edges ///< Of a quad in its own XY plane, in metres
        {
            F32 _left{ 0.f };
            F32 _bottom{ 0.f };
            F32 _right{ 1.f };
            F32 _top{ 1.f };

            [[nodiscard]] bool operator==( const Edges& ) const noexcept = default;
        };

        constexpr F32 MIN_SIDE_LENGTH = 0.001f;
        constexpr F32 MAX_SIDE_LENGTH = 10000.f;

        [[nodiscard]] float2 Size( const Edges& edges ) noexcept;
        [[nodiscard]] Edges Resize( const Edges& edges, const float2& size ) noexcept;

        void SaveEdges( const Edges& edges, const XML::Node& pt );
        [[nodiscard]] bool HasEdges( const XML::Node& pt );
        [[nodiscard]] std::optional<Edges> LoadEdges( const XML::Node& pt );
    }
}

#endif //DVD_QUAD_3D_GEOMETRY_H_
