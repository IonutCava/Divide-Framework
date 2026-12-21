// Copyright (c) 2026 DIVIDE-Studio

#include "Headers/TerrainFields.h"

#include "Core/Headers/TaskPool.h"

namespace Divide
{
    namespace
    {
        /// Wetness reads hollows this many times broader than the ones slope and hollow are measured over: water gathers
        /// in basins, not in every dip
        constexpr F32 BASIN_SMOOTHING_SCALE = 4.f;

        /// Rows of a field one task measures
        constexpr U32 FIELD_ROWS_PER_TASK = 16u;

        /// Unit directions of the ring a hollow is measured on, as X and Y
        constexpr F32 DIAGONAL = 0.70710678f;
        constexpr std::array<std::array<F32, 2u>, 8u> RING_DIRECTIONS
        { {
            {  1.f,       0.f      },
            {  DIAGONAL,  DIAGONAL },
            {  0.f,       1.f      },
            { -DIAGONAL,  DIAGONAL },
            { -1.f,       0.f      },
            { -DIAGONAL, -DIAGONAL },
            {  0.f,      -1.f      },
            {  DIAGONAL, -DIAGONAL }
        } };

        [[nodiscard]] F32 SmoothStep( const F32 from, const F32 to, const F32 value ) noexcept
        {
            const F32 t = std::clamp( (value - from) / (to - from), 0.f, 1.f );
            return t * t * (3.f - 2.f * t);
        }

        /// The texels a hollow is measured against: the ones nearest to a ring a given distance around a texel
        struct HollowRing
        {
            std::array<I32, RING_DIRECTIONS.size()> _x{};
            std::array<I32, RING_DIRECTIONS.size()> _y{};
            /// Mean distance in metres from the texel to the ring's texels. Whole texels seldom lie at the distance asked for.
            F32 _radius = 1.f;
        };

        /// distance must reach the next texel along both axes
        [[nodiscard]] HollowRing MakeHollowRing( const float2 texelSize, const F32 distance ) noexcept
        {
            HollowRing ring{};
            F32 radius = 0.f;
            for ( size_t i = 0u; i < RING_DIRECTIONS.size(); ++i )
            {
                ring._x[i] = to_I32( std::round( RING_DIRECTIONS[i][0] * distance / texelSize.x ) );
                ring._y[i] = to_I32( std::round( RING_DIRECTIONS[i][1] * distance / texelSize.y ) );
                radius += std::hypot( to_F32( ring._x[i] ) * texelSize.x, to_F32( ring._y[i] ) * texelSize.y );
            }
            ring._radius = radius / to_F32( RING_DIRECTIONS.size() );
            return ring;
        }

        /// How far the ground at a texel lies below the mean of the ring around it, per metre of the ring's radius and
        /// within [-1, 1]. A ring that reaches past the grid reads its edge texels: level ground that is not there, which
        /// on a slope looks like a ridge or a hollow. The measurement therefore fades to level over the ring's radius
        /// from the grid's border, where it is level.
        [[nodiscard]] F32 HollowAt( const ScalarField& heights, const I32 x, const I32 y, const float2 texelSize, const HollowRing& ring ) noexcept
        {
            F32 ringHeight = 0.f;
            for ( size_t i = 0u; i < RING_DIRECTIONS.size(); ++i )
            {
                ringHeight += heights.clamped( x + ring._x[i], y + ring._y[i] );
            }
            const F32 hollow = std::clamp( (ringHeight / to_F32( RING_DIRECTIONS.size() ) - heights.clamped( x, y )) / ring._radius, -1.f, 1.f );

            const F32 inset = std::min( to_F32( std::min( x, heights.width() - 1 - x ) ) * texelSize.x,
                                        to_F32( std::min( y, heights.height() - 1 - y ) ) * texelSize.y );
            return hollow * std::clamp( inset / ring._radius, 0.f, 1.f );
        }

        /// The height's rate of change along one axis between two texels, texelSize apart per index. The caller clamps
        /// the two to the grid, so at its ends the measurement shortens instead of flattening.
        [[nodiscard]] F32 Gradient( const F32 before, const F32 after, const I32 fromIndex, const I32 toIndex, const F32 texelSize ) noexcept
        {
            return toIndex > fromIndex ? (after - before) / (to_F32( toIndex - fromIndex ) * texelSize) : 0.f;
        }
    }

    void ForEachFieldRow( TaskPool* pool, const U16 rowCount, const DELEGATE<void, U32, U32>& rows )
    {
        if ( rowCount == 0u )
        {
            return;
        }
        if ( pool == nullptr )
        {
            rows( 0u, rowCount );
            return;
        }

        ParallelForDescriptor descriptor{};
        descriptor._iterCount = rowCount;
        descriptor._partitionSize = FIELD_ROWS_PER_TASK;
        Parallel_For( *pool, descriptor, [&rows]( const U32 firstRow, const U32 endRow )
        {
            rows( firstRow, endRow );
        } );
    }

    TerrainFields BuildTerrainFields( const ScalarField& heights, const float2 texelSize, const TerrainFieldSettings& settings, TaskPool* pool )
    {
        TerrainFields fields{};
        if ( heights.empty() )
        {
            return fields;
        }

        const U16 width = heights.width();
        const U16 height = heights.height();
        // A ring closer than the nearest texel centre would read the texel itself
        const F32 smoothing = std::max( { settings._smoothing, texelSize.x, texelSize.y } );
        const I32 reachX = std::max( to_I32( std::round( smoothing / texelSize.x ) ), 1 );
        const I32 reachY = std::max( to_I32( std::round( smoothing / texelSize.y ) ), 1 );
        const HollowRing hollowRing = MakeHollowRing( texelSize, smoothing );
        const HollowRing basinRing = MakeHollowRing( texelSize, smoothing * BASIN_SMOOTHING_SCALE );
        const F32 lowest = *std::ranges::min_element( heights.texels() );
        const F32 datum = settings._hasWater ? settings._waterLevel : lowest;

        for ( ScalarField& field : fields._fields )
        {
            field = ScalarField( width, height );
        }

        ScalarField& water = fields[TerrainField::WATER];
        if ( settings._hasWater )
        {
            ScalarField submerged( width, height );
            for ( size_t i = 0u; i < submerged.texels().size(); ++i )
            {
                submerged.texels()[i] = heights.texels()[i] <= settings._waterLevel ? 1.f : 0.f;
            }
            water = DistanceField( submerged, 0.5f, texelSize );
        }
        else
        {
            std::ranges::fill( water.texels(), SCALAR_FIELD_NO_DISTANCE );
        }

        const F32 waterReach = std::max( settings._waterReach, TerrainFieldSettings::MIN_WATER_FADE );
        const F32 waterRise = std::max( settings._waterRise, TerrainFieldSettings::MIN_WATER_FADE );
        // Every texel is written by the one band that holds its row
        ForEachFieldRow( pool, height, [&]( const U32 firstRow, const U32 endRow )
        {
            for ( U16 y = to_U16( firstRow ); y < endRow; ++y )
            {
                for ( U16 x = 0u; x < width; ++x )
                {
                    const F32 ground = heights.at( x, y );
                    fields[TerrainField::HEIGHT].at( x, y ) = ground - datum;

                    const I32 west = std::max( x - reachX, 0 );
                    const I32 east = std::min( x + reachX, width - 1 );
                    const I32 south = std::max( y - reachY, 0 );
                    const I32 north = std::min( y + reachY, height - 1 );
                    const F32 gradientX = Gradient( heights.at( to_U16( west ), y ), heights.at( to_U16( east ), y ), west, east, texelSize.x );
                    const F32 gradientY = Gradient( heights.at( x, to_U16( south ) ), heights.at( x, to_U16( north ) ), south, north, texelSize.y );
                    fields[TerrainField::SLOPE].at( x, y ) = Angle::to_DEGREES( Angle::RADIANS_F( std::atan( std::hypot( gradientX, gradientY ) ) ) ).value;

                    fields[TerrainField::HOLLOW].at( x, y ) = HollowAt( heights, x, y, texelSize, hollowRing );

                    const F32 basin = std::max( HollowAt( heights, x, y, texelSize, basinRing ), 0.f );
                    const F32 proximity = settings._hasWater
                                              ? (1.f - SmoothStep( 0.f, waterReach, water.at( x, y ) )) * (1.f - SmoothStep( 0.f, waterRise, ground - settings._waterLevel ))
                                              : 0.f;
                    fields[TerrainField::WETNESS].at( x, y ) = std::max( basin, proximity );
                }
            }
        } );
        return fields;
    }

} //namespace Divide
