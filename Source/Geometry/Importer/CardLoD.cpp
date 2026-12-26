// Copyright (c) 2026 DIVIDE-Studio
#include "Headers/CardLoD.h"

#include "Utility/Headers/XMLNode.h"

#include <bit>
#include <numeric>
#include <span>

namespace Divide::Import
{
    namespace
    {
        constexpr F32 CARD_WELD_CELL = 1e-5f; ///< Part of the submesh's largest extent

        constexpr size_t CARD_GROUP_SIZE = 8u; ///< Neighbours that share out what a level keeps: the coarsest keeps one of them

        struct Card
        {
            float3 _centroid{};
            float3 _min{ F32_MAX };
            float3 _max{ -F32_MAX };
            F32    _area          = 0.f;
            F32    _rank          = 0.f;
            U32    _place         = 0u; ///< Position along a curve that keeps neighbours together
            U32    _vertexCount   = 0u;
            U32    _triangleCount = 0u;
        };

        /// Interleaves the bits of a position in the unit cube, so that sorting by the result keeps neighbours together
        [[nodiscard]] U32 CurvePlace( const float3& position ) noexcept
        {
            U32 place = 0u;
            for ( U8 axis = 0u; axis < 3u; ++axis )
            {
                const U32 cell = to_U32( std::clamp( position[axis], 0.f, 1.f ) * 1023.f );
                for ( U8 bit = 0u; bit < 10u; ++bit )
                {
                    place |= ( ( cell >> bit ) & 1u ) << ( bit * 3u + axis );
                }
            }
            return place;
        }

        /// Where a card's vertex goes when the card grows. A card that would leave LoD 0's box moves back inside.
        [[nodiscard]] float3 GrownPosition( const float3& position, const Card& card, const F32 scale, const float3& boxMin, const float3& boxMax ) noexcept
        {
            float3 result{};
            for ( U8 axis = 0u; axis < 3u; ++axis )
            {
                const F32 low   = card._centroid[axis] + ( card._min[axis] - card._centroid[axis] ) * scale;
                const F32 high  = card._centroid[axis] + ( card._max[axis] - card._centroid[axis] ) * scale;
                const F32 shift = std::max( boxMin[axis] - low, 0.f ) - std::max( high - boxMax[axis], 0.f );
                result[axis] = std::clamp( card._centroid[axis] + ( position[axis] - card._centroid[axis] ) * scale + shift, boxMin[axis], boxMax[axis] );
            }
            return result;
        }

        /// The weld cell of a position, counted from the box's corner. An averaged position can round to just outside the box.
        [[nodiscard]] uint3 WeldCell( const float3& position, const float3& boxMin, const F32 cellSize )
        {
            uint3 cell{};
            for ( U8 axis = 0u; axis < 3u; ++axis )
            {
                cell[axis] = to_U32( std::lround( std::max( position[axis] - boxMin[axis], 0.f ) / cellSize ) );
            }
            return cell;
        }

        [[nodiscard]] vector<uint3> WeldCells( const vector<SubMeshVertex>& vertices, const float3& boxMin, const F32 cellSize )
        {
            vector<uint3> cells( vertices.size() );
            for ( size_t i = 0u; i < vertices.size(); ++i )
            {
                cells[i] = WeldCell( vertices[i].position, boxMin, cellSize );
            }
            return cells;
        }

        /// Gives vertices at the same position the same number, whatever their other attributes are
        [[nodiscard]] vector<U32> WeldByPosition( const vector<uint3>& cells )
        {
            const auto cellOf = [&cells]( const U32 vertex )
            {
                return std::tie( cells[vertex].x, cells[vertex].y, cells[vertex].z );
            };

            vector<U32> order( cells.size() );
            std::iota( order.begin(), order.end(), 0u );
            std::sort( order.begin(), order.end(), [&cellOf]( const U32 lhs, const U32 rhs )
            {
                return cellOf( lhs ) < cellOf( rhs );
            } );

            vector<U32> welded( cells.size() );
            U32 number = 0u;
            for ( size_t i = 0u; i < order.size(); ++i )
            {
                number += i > 0u && cellOf( order[i] ) != cellOf( order[i - 1u] ) ? 1u : 0u;
                welded[order[i]] = number;
            }
            return welded;
        }

        /// The connected piece of every triangle, numbered in the order LoD 0 first draws them
        [[nodiscard]] vector<U32> ConnectedPieces( const vector<U32>& indices, const vector<U32>& welded, U32& pieceCountOut )
        {
            vector<U32> parent( welded.size() );
            std::iota( parent.begin(), parent.end(), 0u );
            const auto rootOf = [&parent]( U32 vertex )
            {
                while ( parent[vertex] != vertex )
                {
                    parent[vertex] = parent[parent[vertex]];
                    vertex = parent[vertex];
                }
                return vertex;
            };

            for ( size_t i = 0u; i < indices.size(); i += 3u )
            {
                const U32 root = rootOf( welded[indices[i]] );
                parent[rootOf( welded[indices[i + 1u]] )] = root;
                parent[rootOf( welded[indices[i + 2u]] )] = root;
            }

            pieceCountOut = 0u;
            vector<U32> pieceOfRoot( welded.size(), U32_MAX );
            vector<U32> pieces( indices.size() / 3u );
            for ( size_t triangle = 0u; triangle < pieces.size(); ++triangle )
            {
                U32& piece = pieceOfRoot[rootOf( welded[indices[triangle * 3u]] )];
                if ( piece == U32_MAX )
                {
                    piece = pieceCountOut++;
                }
                pieces[triangle] = piece;
            }
            return pieces;
        }

        /// A number in [0, 1] that depends on the weld cell alone
        [[nodiscard]] F32 CellHash( const uint3& cell ) noexcept
        {
            U32 hash = 2166136261u;
            for ( const U32 value : { cell.x, cell.y, cell.z } )
            {
                hash = ( hash ^ value ) * 16777619u;
            }
            hash ^= hash >> 15u;
            hash *= 0x2C1B3C6Du;
            hash ^= hash >> 12u;
            return to_F32( hash & 0xFFFFu ) / 65535.f;
        }
    }

    CardLoDSettings ReadCardLoDSettings( const XML::Node& importSettings, const std::string_view source )
    {
        CardLoDSettings settings{};
        const XML::Node cardLoD = importSettings.child( "cardLoD" );
        if ( !cardLoD )
        {
            return settings;
        }

        for ( const XML::Node material : cardLoD.children( "material" ) )
        {
            if ( const std::string_view name = material.text(); !name.empty() )
            {
                settings._materials.emplace_back( name.data(), name.size() );
            }
        }
        if ( settings._materials.empty() )
        {
            Console::warnfn( "Mesh import settings '{}': cardLoD names no material and is ignored", source );
        }
        // Order and repeats do not change the levels, so they must not change the cache name
        std::sort( settings._materials.begin(), settings._materials.end() );
        settings._materials.erase( std::unique( settings._materials.begin(), settings._materials.end() ), settings._materials.end() );

        const F32 maxScale = cardLoD.attribute( "maxScale", settings._maxScale );
        if ( std::isfinite( maxScale ) && maxScale >= 1.f )
        {
            settings._maxScale = maxScale;
        }
        else
        {
            Console::warnfn( "Mesh import settings '{}': cardLoD maxScale must be at least 1. Using {}", source, settings._maxScale );
        }

        const F32 fullness = cardLoD.attribute( "fullness", settings._fullness );
        if ( std::isfinite( fullness ) && fullness >= 1.f && fullness <= MAX_CARD_LOD_FULLNESS )
        {
            settings._fullness = fullness;
        }
        else
        {
            Console::warnfn( "Mesh import settings '{}': cardLoD fullness must be from 1 to {}. Using {}", source, MAX_CARD_LOD_FULLNESS, settings._fullness );
        }
        return settings;
    }

    string CardLoDCacheSuffix( const CardLoDSettings& settings )
    {
        if ( settings._materials.empty() )
        {
            return {};
        }

        string suffix = Util::StringFormat( ".cards-v3-{:08x}", std::bit_cast<U32>( settings._maxScale ) );
        if ( settings._fullness != 1.f )
        {
            suffix += Util::StringFormat( "-f{:08x}", std::bit_cast<U32>( settings._fullness ) );
        }
        for ( const string& material : settings._materials )
        {
            // The length keeps two lists apart whose names join to the same text
            suffix += Util::StringFormat( "-{}:{}", material.size(), material );
        }
        return suffix;
    }

    size_t BuildCardLoDs( SubMeshData& subMesh, const F32 maxScale, const F32 fullness )
    {
        const vector<U32>& lod0 = subMesh._indices[0];
        if ( lod0.empty() || subMesh._vertices.empty() )
        {
            return 0u;
        }

        const size_t lod0VertexCount = subMesh._vertices.size();
        float3 boxMin = subMesh._vertices.front().position;
        float3 boxMax = boxMin;
        for ( const SubMeshVertex& vertex : subMesh._vertices )
        {
            for ( U8 axis = 0u; axis < 3u; ++axis )
            {
                boxMin[axis] = std::min( boxMin[axis], vertex.position[axis] );
                boxMax[axis] = std::max( boxMax[axis], vertex.position[axis] );
            }
        }
        const float3 extent = boxMax - boxMin;
        const F32 cellSize = std::max( std::max( std::max( extent.x, extent.y ), extent.z ) * CARD_WELD_CELL, EPSILON_F32 );

        const vector<U32> welded = WeldByPosition( WeldCells( subMesh._vertices, boxMin, cellSize ) );
        U32 pieceCount = 0u;
        const vector<U32> pieces = ConnectedPieces( lod0, welded, pieceCount );

        vector<Card> cards( pieceCount );
        vector<U32> pieceOfVertex( lod0VertexCount, U32_MAX );
        for ( size_t i = 0u; i < lod0.size(); ++i )
        {
            const U32 piece = pieces[i / 3u];
            Card& card = cards[piece];
            if ( i % 3u == 0u )
            {
                const float3& corner = subMesh._vertices[lod0[i]].position;
                const float3 edge1 = subMesh._vertices[lod0[i + 1u]].position - corner;
                const float3 edge2 = subMesh._vertices[lod0[i + 2u]].position - corner;
                card._area += Cross( edge1, edge2 ).length() * 0.5f;
                ++card._triangleCount;
            }
            if ( pieceOfVertex[lod0[i]] == U32_MAX )
            {
                pieceOfVertex[lod0[i]] = piece;
                const float3& position = subMesh._vertices[lod0[i]].position;
                card._centroid += position;
                card._min = Min( card._min, position );
                card._max = Max( card._max, position );
                ++card._vertexCount;
            }
        }

        vector<U32> ranked;
        ranked.reserve( pieceCount );
        F32 totalArea = 0.f;
        for ( U32 piece = 0u; piece < pieceCount; ++piece )
        {
            Card& card = cards[piece];
            if ( card._triangleCount > MAX_CARD_TRIANGLES )
            {
                continue;
            }

            card._centroid /= to_F32( card._vertexCount );
            // Area alone would always drop the same kind of card
            card._rank = card._area * ( 0.5f + 0.5f * CellHash( WeldCell( card._centroid, boxMin, cellSize ) ) );
            const auto share = [&card, &boxMin, &extent]( const U8 axis )
            {
                return extent[axis] > 0.f ? ( card._centroid[axis] - boxMin[axis] ) / extent[axis] : 0.f;
            };
            card._place = CurvePlace( float3{ share( 0u ), share( 1u ), share( 2u ) } );
            totalArea += card._area;
            ranked.push_back( piece );
        }
        if ( ranked.empty() || totalArea <= 0.f )
        {
            return 0u;
        }
        // Every group of neighbours keeps its best cards, so that no part of the crown thins out before another
        std::sort( ranked.begin(), ranked.end(), [&cards]( const U32 lhs, const U32 rhs )
        {
            return cards[lhs]._place != cards[rhs]._place ? cards[lhs]._place < cards[rhs]._place : lhs < rhs;
        } );
        const auto groupAt = [&ranked]( const size_t first )
        {
            return std::span<U32>{ ranked }.subspan( first, std::min( CARD_GROUP_SIZE, ranked.size() - first ) );
        };
        for ( size_t first = 0u; first < ranked.size(); first += CARD_GROUP_SIZE )
        {
            const std::span<U32> group = groupAt( first );
            std::sort( group.begin(), group.end(), [&cards]( const U32 lhs, const U32 rhs )
            {
                return cards[lhs]._rank != cards[rhs]._rank ? cards[lhs]._rank > cards[rhs]._rank : lhs < rhs;
            } );
        }

        // Every simplified triangle stays within one piece, so its first vertex tells which
        const auto otherTriangles = [&cards, &pieceOfVertex]( const vector<U32>& indices )
        {
            vector<U32> result;
            for ( size_t i = 0u; i < indices.size(); i += 3u )
            {
                if ( cards[pieceOfVertex[indices[i]]]._triangleCount > MAX_CARD_TRIANGLES )
                {
                    result.insert( result.end(), indices.begin() + i, indices.begin() + i + 3u );
                }
            }
            return result;
        };

        U8 lodCount = 1u;
        std::array<vector<U32>, MAX_LOD_LEVELS> levels{};
        vector<U32> others = otherTriangles( lod0 );
        vector<U32> copyOf( lod0VertexCount );
        const F32 coarsestFullness = std::clamp( fullness, 1.f, MAX_CARD_LOD_FULLNESS );
        vector<F32> cardScale( pieceCount ); ///< Zero for a dropped card
        for ( U8 lod = 1u; lod < MAX_LOD_LEVELS; ++lod )
        {
            const size_t firstCopy     = subMesh._vertices.size();
            const F32    levelFullness = 1.f + ( coarsestFullness - 1.f ) * to_F32( lod ) / to_F32( MAX_LOD_LEVELS - 1u );
            const F32    levelShare    = CARD_LOD_SHARES[lod] * levelFullness;
            std::fill( cardScale.begin(), cardScale.end(), 0.f );
            for ( size_t first = 0u; first < ranked.size(); first += CARD_GROUP_SIZE )
            {
                const std::span<U32> group = groupAt( first );
                const auto keptCards = group.first( to_size( std::ceil( to_F32( group.size() ) * levelShare ) ) );
                const auto areaOf = [&cards]( const std::span<const U32> pieceList )
                {
                    return std::accumulate( pieceList.begin(), pieceList.end(), 0.f, [&cards]( const F32 area, const U32 piece )
                    {
                        return area + cards[piece]._area;
                    } );
                };
                const F32 keptArea   = areaOf( keptCards );
                const F32 wantedArea = areaOf( group ) * levelFullness;
                const F32 groupScale = keptArea > 0.f ? std::clamp( std::sqrt( wantedArea / keptArea ), 1.f, maxScale ) : 1.f;
                for ( const U32 piece : keptCards )
                {
                    F32 scale = groupScale;
                    for ( U8 axis = 0u; axis < 3u; ++axis )
                    {
                        const F32 size = cards[piece]._max[axis] - cards[piece]._min[axis];
                        scale = size > cellSize ? std::min( scale, std::max( extent[axis] / size, 1.f ) ) : scale;
                    }
                    cardScale[piece] = scale;
                }
            }

            if ( lod < subMesh._lodCount )
            {
                others = otherTriangles( subMesh._indices[lod] );
            }
            vector<U32>& indices = levels[lod];
            indices = others;
            std::fill( copyOf.begin(), copyOf.end(), U32_MAX );
            // LoD 0's draw order is kept: it was already ordered for overdraw
            for ( size_t i = 0u; i < lod0.size(); ++i )
            {
                const U32 vertex = lod0[i];
                const Card& card = cards[pieces[i / 3u]];
                if ( const F32 scale = cardScale[pieces[i / 3u]]; scale > 0.f )
                {
                    if ( copyOf[vertex] == U32_MAX )
                    {
                        SubMeshVertex copy = subMesh._vertices[vertex];
                        copy.position = GrownPosition( copy.position, card, scale, boxMin, boxMax );
                        copyOf[vertex] = to_U32( subMesh._vertices.size() );
                        subMesh._vertices.push_back( copy );
                    }
                    indices.push_back( copyOf[vertex] );
                }
            }

            if ( indices.size() >= ( lod == 1u ? lod0 : levels[lod - 1u] ).size() )
            {
                // Too few cards to drop any more
                subMesh._vertices.resize( firstCopy );
                break;
            }
            ++lodCount;
        }
        if ( lodCount == 1u )
        {
            return 0u;
        }

        for ( U8 lod = 1u; lod < MAX_LOD_LEVELS; ++lod )
        {
            subMesh._indices[lod] = lod < lodCount ? MOV( levels[lod] ) : vector<U32>{};
        }
        subMesh._lodCount = lodCount;
        return ranked.size();
    }
} // namespace Divide::Import
