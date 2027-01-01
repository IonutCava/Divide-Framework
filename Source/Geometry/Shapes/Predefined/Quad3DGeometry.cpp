// Copyright (c) 2026 DIVIDE-Studio

#include "Headers/Quad3DGeometry.h"

#include "Utility/Headers/XMLNode.h"
#include "Utility/Headers/Localization.h"

namespace Divide::Quad3DGeometry
{
    namespace
    {
        constexpr const char* EDGES_NODE_NAME = "edges";
    }

    float2 Size( const Edges& edges ) noexcept
    {
        return { edges._right - edges._left, edges._top - edges._bottom };
    }

    Edges Resize( const Edges& edges, const float2& size ) noexcept
    {
        const float2 centre{ ( edges._left + edges._right ) * 0.5f, ( edges._bottom + edges._top ) * 0.5f };
        const F32    halfWidth  = CLAMPED( size.x, MIN_SIDE_LENGTH, MAX_SIDE_LENGTH ) * 0.5f;
        const F32    halfHeight = CLAMPED( size.y, MIN_SIDE_LENGTH, MAX_SIDE_LENGTH ) * 0.5f;

        return Edges
        {
            ._left   = centre.x - halfWidth,
            ._bottom = centre.y - halfHeight,
            ._right  = centre.x + halfWidth,
            ._top    = centre.y + halfHeight
        };
    }

    void SaveEdges( const Edges& edges, const XML::Node& pt )
    {
        const XML::Node node = pt.ensureChild( EDGES_NODE_NAME );
        node.setAttribute( "left", edges._left );
        node.setAttribute( "bottom", edges._bottom );
        node.setAttribute( "right", edges._right );
        node.setAttribute( "top", edges._top );
    }

    bool HasEdges( const XML::Node& pt )
    {
        return pt.child( EDGES_NODE_NAME ).valid();
    }

    std::optional<Edges> LoadEdges( const XML::Node& pt )
    {
        const XML::Node node = pt.child( EDGES_NODE_NAME );
        if ( !node.valid() )
        {
            return std::nullopt;
        }

        constexpr F32 missing = std::numeric_limits<F32>::quiet_NaN();
        const Edges edges
        {
            ._left   = node.attribute<F32>( "left", missing ),
            ._bottom = node.attribute<F32>( "bottom", missing ),
            ._right  = node.attribute<F32>( "right", missing ),
            ._top    = node.attribute<F32>( "top", missing )
        };

        const float2 size = Size( edges );
        if ( !( std::isfinite( size.x ) && std::isfinite( size.y ) && size.x > 0.f && size.y > 0.f ) )
        {
            Console::errorfn( LOCALE_STR( "ERROR_GEOM_IGNORING_QUAD_EDGES_THAT_DO_NOT" ),
                              edges._left, edges._bottom, edges._right, edges._top );
            return std::nullopt;
        }
        return edges;
    }
}
