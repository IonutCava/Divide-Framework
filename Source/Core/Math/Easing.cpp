// Copyright (c) 2026 DIVIDE-Studio

#include "Headers/Easing.h"

namespace Divide
{
    namespace
    {
        constexpr F32 g_backC1 = 1.70158f;
        constexpr F32 g_backC2 = g_backC1 * 1.525f;
        constexpr F32 g_backC3 = g_backC1 + 1.f;
        constexpr F32 g_elasticC4 = (2.f * M_PI_f) / 3.f;
        constexpr F32 g_elasticC5 = (2.f * M_PI_f) / 4.5f;

        [[nodiscard]] F32 OutBounce( const F32 x ) noexcept
        {
            constexpr F32 n1 = 7.5625f;
            constexpr F32 d1 = 2.75f;

            if ( x < 1.f / d1 )
            {
                return n1 * x * x;
            }
            if ( x < 2.f / d1 )
            {
                return n1 * SQUARED( x - 1.5f / d1 ) + 0.75f;
            }
            if ( x < 2.5f / d1 )
            {
                return n1 * SQUARED( x - 2.25f / d1 ) + 0.9375f;
            }

            return n1 * SQUARED( x - 2.625f / d1 ) + 0.984375f;
        }
    }

    namespace TypeUtil
    {
        const char* EaseTypeToString( const EaseType type ) noexcept
        {
            return Names::easeType[to_base( type )];
        }

        EaseType StringToEaseType( const std::string_view name ) noexcept
        {
            for ( U8 i = 0u; i < to_U8( EaseType::COUNT ); ++i )
            {
                if ( name == Names::easeType[i] )
                {
                    return static_cast<EaseType>(i);
                }
            }

            return EaseType::COUNT;
        }
    }

    F32 Ease( const EaseType type, const F32 t ) noexcept
    {
        const F32 x = CLAMPED_01( t );

        switch ( type )
        {
            case EaseType::LINEAR:         return x;
            case EaseType::SMOOTH_STEP:    return x * x * (3.f - 2.f * x);
            case EaseType::IN_SINE:        return 1.f - std::cos( (x * M_PI_f) * 0.5f );
            case EaseType::OUT_SINE:       return std::sin( (x * M_PI_f) * 0.5f );
            case EaseType::IN_OUT_SINE:    return -(std::cos( M_PI_f * x ) - 1.f) * 0.5f;
            case EaseType::IN_QUAD:        return x * x;
            case EaseType::OUT_QUAD:       return 1.f - SQUARED( 1.f - x );
            case EaseType::IN_OUT_QUAD:    return x < 0.5f ? 2.f * x * x : 1.f - SQUARED( -2.f * x + 2.f ) * 0.5f;
            case EaseType::IN_CUBIC:       return x * x * x;
            case EaseType::OUT_CUBIC:      return 1.f - std::pow( 1.f - x, 3.f );
            case EaseType::IN_OUT_CUBIC:   return x < 0.5f ? 4.f * x * x * x : 1.f - std::pow( -2.f * x + 2.f, 3.f ) * 0.5f;
            case EaseType::IN_QUART:       return x * x * x * x;
            case EaseType::OUT_QUART:      return 1.f - std::pow( 1.f - x, 4.f );
            case EaseType::IN_OUT_QUART:   return x < 0.5f ? 8.f * x * x * x * x : 1.f - std::pow( -2.f * x + 2.f, 4.f ) * 0.5f;
            case EaseType::IN_QUINT:       return x * x * x * x * x;
            case EaseType::OUT_QUINT:      return 1.f - std::pow( 1.f - x, 5.f );
            case EaseType::IN_OUT_QUINT:   return x < 0.5f ? 16.f * x * x * x * x * x : 1.f - std::pow( -2.f * x + 2.f, 5.f ) * 0.5f;
            case EaseType::IN_EXPO:        return x == 0.f ? 0.f : std::pow( 2.f, 10.f * x - 10.f );
            case EaseType::OUT_EXPO:       return x == 1.f ? 1.f : 1.f - std::pow( 2.f, -10.f * x );
            case EaseType::IN_OUT_EXPO:    return x == 0.f ? 0.f
                                                : x == 1.f ? 1.f
                                                : x < 0.5f ? std::pow( 2.f, 20.f * x - 10.f ) * 0.5f
                                                           : (2.f - std::pow( 2.f, -20.f * x + 10.f )) * 0.5f;
            case EaseType::IN_CIRC:        return 1.f - std::sqrt( 1.f - x * x );
            case EaseType::OUT_CIRC:       return std::sqrt( 1.f - SQUARED( x - 1.f ) );
            case EaseType::IN_OUT_CIRC:    return x < 0.5f ? (1.f - std::sqrt( 1.f - SQUARED( 2.f * x ) )) * 0.5f
                                                           : (std::sqrt( 1.f - SQUARED( -2.f * x + 2.f ) ) + 1.f) * 0.5f;
            case EaseType::IN_BACK:        return g_backC3 * x * x * x - g_backC1 * x * x;
            case EaseType::OUT_BACK:       return 1.f + g_backC3 * (x - 1.f) * (x - 1.f) * (x - 1.f) + g_backC1 * SQUARED( x - 1.f );
            case EaseType::IN_OUT_BACK:    return x < 0.5f ? SQUARED( 2.f * x ) * ((g_backC2 + 1.f) * (2.f * x) - g_backC2) * 0.5f
                                                           : (SQUARED( 2.f * x - 2.f ) * ((g_backC2 + 1.f) * (2.f * x - 2.f) + g_backC2) + 2.f) * 0.5f;
            case EaseType::IN_ELASTIC:     return x == 0.f || x == 1.f ? x
                                                : -std::pow( 2.f, 10.f * x - 10.f ) * std::sin( (10.f * x - 10.75f) * g_elasticC4 );
            case EaseType::OUT_ELASTIC:    return x == 0.f || x == 1.f ? x
                                                : std::pow( 2.f, -10.f * x ) * std::sin( (10.f * x - 0.75f) * g_elasticC4 ) + 1.f;
            case EaseType::IN_OUT_ELASTIC: return x == 0.f || x == 1.f ? x
                                                : x < 0.5f ? -std::pow( 2.f, 20.f * x - 10.f ) * std::sin( (20.f * x - 11.125f) * g_elasticC5 ) * 0.5f
                                                           : std::pow( 2.f, -20.f * x + 10.f ) * std::sin( (20.f * x - 11.125f) * g_elasticC5 ) * 0.5f + 1.f;
            case EaseType::IN_BOUNCE:      return 1.f - OutBounce( 1.f - x );
            case EaseType::OUT_BOUNCE:     return OutBounce( x );
            case EaseType::IN_OUT_BOUNCE:  return x < 0.5f ? (1.f - OutBounce( 1.f - 2.f * x )) * 0.5f
                                                           : (1.f + OutBounce( 2.f * x - 1.f )) * 0.5f;
            case EaseType::CUBIC_BEZIER:
            {
                const EaseCurve defaultCurve{};
                return CubicBezierEase( defaultCurve._controlPoint1, defaultCurve._controlPoint2, x );
            }
            case EaseType::COUNT: break;
        }

        return x;
    }

    F32 Ease( const EaseCurve& curve, const F32 t ) noexcept
    {
        return curve._type == EaseType::CUBIC_BEZIER
                            ? CubicBezierEase( curve._controlPoint1, curve._controlPoint2, t )
                            : Ease( curve._type, t );
    }

    F32 CubicBezierEase( const float2 controlPoint1, const float2 controlPoint2, const F32 t ) noexcept
    {
        const F32 x = CLAMPED_01( t );
        const F32 x1 = CLAMPED_01( controlPoint1.x );
        const F32 x2 = CLAMPED_01( controlPoint2.x );

        // Polynomial coefficients of the curve's x(s) and y(s), with P0 = (0, 0) and P3 = (1, 1)
        const F32 cx = 3.f * x1;
        const F32 bx = 3.f * (x2 - x1) - cx;
        const F32 ax = 1.f - cx - bx;
        const F32 cy = 3.f * controlPoint1.y;
        const F32 by = 3.f * (controlPoint2.y - controlPoint1.y) - cy;
        const F32 ay = 1.f - cy - by;

        const auto sampleX = [ax, bx, cx]( const F32 s ) noexcept { return ((ax * s + bx) * s + cx) * s; };
        const auto sampleY = [ay, by, cy]( const F32 s ) noexcept { return ((ay * s + by) * s + cy) * s; };
        const auto slopeX  = [ax, bx, cx]( const F32 s ) noexcept { return (3.f * ax * s + 2.f * bx) * s + cx; };

        constexpr F32 tolerance = 1e-6f;

        // Solve x(s) = x: Newton-Raphson on the parameter step, then bisection fallback.
        // Converge on |ds| / |dy| rather than x-residual alone so flat slopes do not early-out wrongly.
        // x(s) is monotonic on [0, 1] because both x control points are clamped to [0, 1].
        F32 s = x;
        F32 previousY = sampleY( s );
        for ( U8 i = 0u; i < 8u; ++i )
        {
            const F32 error = sampleX( s ) - x;
            const F32 slope = slopeX( s );
            if ( std::abs( slope ) < tolerance )
            {
                break;
            }

            const F32 ds = error / slope;
            s -= ds;
            if ( s < 0.f || s > 1.f )
            {
                break;
            }

            const F32 y = sampleY( s );
            if ( std::abs( ds ) < tolerance || std::abs( y - previousY ) < tolerance )
            {
                return y;
            }

            previousY = y;
        }

        F32 low = 0.f;
        F32 high = 1.f;
        s = x;
        for ( U8 i = 0u; i < 32u; ++i )
        {
            // Interval width only: an x-residual exit near a flat tangent can leave a large y error
            if ( (high - low) < tolerance )
            {
                break;
            }

            if ( sampleX( s ) < x )
            {
                low = s;
            }
            else
            {
                high = s;
            }
            s = (low + high) * 0.5f;
        }

        return sampleY( s );
    }

    float3 CatmullRom( const float3& p0, const float3& p1, const float3& p2, const float3& p3, const F32 t ) noexcept
    {
        if ( p1.distanceSquared( p2 ) < EPSILON_F32 )
        {
            return p1;
        }

        // Centripetal knot spacing: the square root of each chord length. Coincident neighbours reuse the middle spacing.
        const F32 dt1 = std::pow( p1.distanceSquared( p2 ), 0.25f );
        F32 dt0 = std::pow( p0.distanceSquared( p1 ), 0.25f );
        F32 dt2 = std::pow( p2.distanceSquared( p3 ), 0.25f );
        if ( dt0 < EPSILON_F32 )
        {
            dt0 = dt1;
        }
        if ( dt2 < EPSILON_F32 )
        {
            dt2 = dt1;
        }

        // Tangents at p1 and p2 for the non-uniform parameterisation, rescaled to the [0, 1] segment
        const float3 m1 = ((p1 - p0) / dt0 - (p2 - p0) / (dt0 + dt1) + (p2 - p1) / dt1) * dt1;
        const float3 m2 = ((p2 - p1) / dt1 - (p3 - p1) / (dt1 + dt2) + (p3 - p2) / dt2) * dt1;

        // Cubic Hermite basis
        const F32 t2 = t * t;
        const F32 t3 = t2 * t;
        const float3 c2 = p2 * 3.f - p1 * 3.f - m1 * 2.f - m2;
        const float3 c3 = p1 * 2.f - p2 * 2.f + m1 + m2;

        return p1 + m1 * t + c2 * t2 + c3 * t3;
    }

} //namespace Divide
