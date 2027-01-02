// Copyright (c) 2026 DIVIDE-Studio

#include "Headers/ScalarField.h"

namespace Divide
{
    namespace
    {
        /// A squared distance no pass has reached from a texel of the region
        constexpr D64 UNREACHED = std::numeric_limits<D64>::max();

        /// One axis of the exact distance transform: for every position p along a line of count texels spacing apart,
        /// the lowest of squared[q] + ((p - q) * spacing) squared over the reached positions q, as the lower envelope
        /// of one parabola per reached position. hull and bounds are scratch of count and count + 1 elements.
        /// ref: P. Felzenszwalb, D. Huttenlocher, "Distance Transforms of Sampled Functions", 2012
        void TransformLine( const std::span<const D64> squared,
                            const std::span<D64> squaredOut,
                            const std::span<I32> hull,
                            const std::span<D64> bounds,
                            const D64 spacing )
        {
            const I32 count = to_I32( squared.size() );
            const D64 spacingSq = spacing * spacing;

            I32 last = -1;
            for ( I32 q = 0; q < count; ++q )
            {
                if ( squared[q] == UNREACHED )
                {
                    continue;
                }
                D64 start = std::numeric_limits<D64>::lowest();
                while ( last >= 0 )
                {
                    // Where the parabola rooted at q drops below the hull's last one
                    const I32 p = hull[last];
                    start = ((squared[q] + spacingSq * q * q) - (squared[p] + spacingSq * p * p)) / (2.0 * spacingSq * (q - p));
                    if ( start > bounds[last] )
                    {
                        break;
                    }
                    --last;
                }
                ++last;
                hull[last]       = q;
                bounds[last]     = last == 0 ? std::numeric_limits<D64>::lowest() : start;
                bounds[last + 1] = std::numeric_limits<D64>::max();
            }

            if ( last < 0 )
            {
                std::ranges::fill( squaredOut, UNREACHED );
                return;
            }

            I32 current = 0;
            for ( I32 p = 0; p < count; ++p )
            {
                while ( bounds[current + 1] < p )
                {
                    ++current;
                }
                const I32 q = hull[current];
                squaredOut[p] = squared[q] + spacingSq * (p - q) * (p - q);
            }
        }

        /// DistanceField to the texels that hold at least threshold, or with invert to the ones that hold less
        [[nodiscard]] ScalarField DistanceToRegion( const ScalarField& field, const F32 threshold, const float2 texelSize, const bool invert )
        {
            const U16 width = field.width();
            const U16 height = field.height();
            ScalarField distances( width, height, SCALAR_FIELD_NO_DISTANCE );
            if ( field.empty() )
            {
                return distances;
            }

            const size_t longest = std::max( width, height );
            vector<D64> line( longest );
            vector<D64> lineOut( longest );
            vector<I32> hull( longest );
            vector<D64> bounds( longest + 1u );
            vector<D64> squared( to_size( width ) * height );

            for ( U16 y = 0u; y < height; ++y )
            {
                for ( U16 x = 0u; x < width; ++x )
                {
                    line[x] = ((field.at( x, y ) >= threshold) != invert) ? 0.0 : UNREACHED;
                }
                TransformLine( { line.data(), width }, { &squared[to_size( y ) * width], width }, { hull.data(), width }, { bounds.data(), width + 1u }, texelSize.x );
            }
            for ( U16 x = 0u; x < width; ++x )
            {
                for ( U16 y = 0u; y < height; ++y )
                {
                    line[y] = squared[to_size( y ) * width + x];
                }
                TransformLine( { line.data(), height }, { lineOut.data(), height }, { hull.data(), height }, { bounds.data(), height + 1u }, texelSize.y );
                for ( U16 y = 0u; y < height; ++y )
                {
                    if ( lineOut[y] != UNREACHED )
                    {
                        distances.at( x, y ) = to_F32( std::sqrt( lineOut[y] ) );
                    }
                }
            }
            return distances;
        }

        /// One axis of the box blur, from source to target, along lines of count texels stride apart
        void BlurLines( const std::span<const F32> source,
                        const std::span<F32> target,
                        const size_t lineCount,
                        const size_t lineStride,
                        const size_t count,
                        const size_t stride,
                        const U16 radius,
                        vector<D64>& sums )
        {
            const D64 taps = 2.0 * radius + 1.0;
            sums.resize( count + 1u );
            for ( size_t line = 0u; line < lineCount; ++line )
            {
                const size_t first = line * lineStride;
                sums[0] = 0.0;
                for ( size_t i = 0u; i < count; ++i )
                {
                    sums[i + 1u] = sums[i] + source[first + i * stride];
                }
                const D64 firstValue = source[first];
                const D64 lastValue = source[first + (count - 1u) * stride];
                for ( size_t i = 0u; i < count; ++i )
                {
                    const size_t from = i > radius ? i - radius : 0u;
                    const size_t to = std::min( i + radius, count - 1u );
                    // Taps past either end of the line read its end texel
                    const D64 before = radius > i ? to_D64( radius - i ) : 0.0;
                    const D64 after = i + radius > count - 1u ? to_D64( i + radius - (count - 1u) ) : 0.0;
                    target[first + i * stride] = to_F32( (sums[to + 1u] - sums[from] + before * firstValue + after * lastValue) / taps );
                }
            }
        }
    }

    ScalarField::ScalarField( const U16 width, const U16 height, const F32 value )
        : _texels( to_size( width ) * height, value )
        , _width( width )
        , _height( height )
    {
    }

    F32 ScalarField::clamped( const I32 x, const I32 y ) const noexcept
    {
        if ( empty() )
        {
            return 0.f;
        }
        return at( to_U16( std::clamp( x, 0, _width - 1 ) ), to_U16( std::clamp( y, 0, _height - 1 ) ) );
    }

    F32 ScalarField::sample( const float2 uv ) const noexcept
    {
        if ( empty() )
        {
            return 0.f;
        }

        const F32 x = uv.x * _width - 0.5f;
        const F32 y = uv.y * _height - 0.5f;
        const F32 cellX = std::floor( x );
        const F32 cellY = std::floor( y );
        const I32 x0 = to_I32( cellX );
        const I32 y0 = to_I32( cellY );
        return Lerp( Lerp( clamped( x0, y0 ), clamped( x0 + 1, y0 ), x - cellX ),
                     Lerp( clamped( x0, y0 + 1 ), clamped( x0 + 1, y0 + 1 ), x - cellX ),
                     y - cellY );
    }

    void BlurField( ScalarField& fieldInOut, const U16 radiusTexels )
    {
        if ( radiusTexels == 0u || fieldInOut.empty() )
        {
            return;
        }

        const size_t width = fieldInOut.width();
        const size_t height = fieldInOut.height();
        vector<F32> rows( width * height );
        vector<D64> sums;
        BlurLines( fieldInOut.texels(), { rows.data(), rows.size() }, height, width, width, 1u, radiusTexels, sums );
        BlurLines( { rows.data(), rows.size() }, fieldInOut.texels(), width, 1u, height, width, radiusTexels, sums );
    }

    ScalarField DistanceField( const ScalarField& field, const F32 threshold, const float2 texelSize )
    {
        return DistanceToRegion( field, threshold, texelSize, false );
    }

    ScalarField SignedDistanceField( const ScalarField& field, const F32 threshold, const float2 texelSize )
    {
        ScalarField signedDistances = DistanceToRegion( field, threshold, texelSize, true );
        const ScalarField toRegion = DistanceToRegion( field, threshold, texelSize, false );
        const std::span<F32> inside = signedDistances.texels();
        const std::span<const F32> outside = toRegion.texels();
        for ( size_t i = 0u; i < inside.size(); ++i )
        {
            // A texel is zero away from its own side, so one of the two distances is always zero
            if ( outside[i] > 0.f )
            {
                inside[i] = -outside[i];
            }
        }
        return signedDistances;
    }

} //namespace Divide
