// Copyright (c) 2026 DIVIDE-Studio

#include "Headers/CloudDrift.h"
#include "Utility/Headers/XMLNode.h"
#include "Utility/Headers/Localization.h"

namespace Divide
{
    CloudDrift LoadCloudDrift( const XML::Node& sceneTree )
    {
        CloudDrift drift{};
        const XML::Node clouds = sceneTree.child( "dayNight" ).child( "clouds" );
        if ( !clouds )
        {
            return drift;
        }

        const F32 rate = clouds.attribute( "driftPerSecond", drift._coveragePerSecond );
        const F32 min = clouds.attribute( "minCoverage", drift._minCoverage );
        const F32 max = clouds.attribute( "maxCoverage", drift._maxCoverage );
        if ( !std::isfinite( rate ) || !std::isfinite( min ) || !std::isfinite( max ) || rate < 0.f || min < 0.f || max > 1.f || min > max )
        {
            Console::warnfn( LOCALE_STR( "WARN_SKY_INVALID_SCENE_DAYNIGHT_CLOUDS_DRIFT_SETTINGS" ) );
            return drift;
        }

        drift._coveragePerSecond = rate;
        drift._minCoverage = min;
        drift._maxCoverage = max;
        return drift;
    }

    void SaveCloudDrift( const XML::Node& sceneTree, const CloudDrift& drift )
    {
        const XML::Node clouds = sceneTree.ensureChild( "dayNight" ).ensureChild( "clouds" );
        clouds.setAttribute( "driftPerSecond", drift._coveragePerSecond );
        clouds.setAttribute( "minCoverage", drift._minCoverage );
        clouds.setAttribute( "maxCoverage", drift._maxCoverage );
    }

    F32 DriftCloudCoverage( const F32 coverage, const CloudDrift& drift, bool& increasing, const F32 deltaSeconds ) noexcept
    {
        if ( drift._coveragePerSecond <= 0.f )
        {
            return coverage;
        }

        if ( coverage >= drift._maxCoverage )
        {
            increasing = false;
        }
        else if ( coverage <= drift._minCoverage )
        {
            increasing = true;
        }

        const F32 step = drift._coveragePerSecond * deltaSeconds;
        return increasing ? std::min( coverage + step, drift._maxCoverage ) : std::max( coverage - step, drift._minCoverage );
    }

    F32 CloudCoverageAt( const CloudDrift& drift, const D64 seconds, bool& increasingOut ) noexcept
    {
        const D64 range = to_D64( drift._maxCoverage ) - to_D64( drift._minCoverage );
        if ( range <= 0.0 )
        {
            increasingOut = true;
            return drift._minCoverage;
        }

        const D64 travelled = std::fmod( std::abs( seconds ) * to_D64( drift._coveragePerSecond ), 2.0 * range );
        increasingOut = ( travelled < range ) == ( seconds >= 0.0 );
        return to_F32( to_D64( drift._minCoverage ) + std::min( travelled, 2.0 * range - travelled ) );
    }

    float3 CloudClock::update( const D64 seconds, const float3& velocity ) noexcept
    {
        if ( _velocity != velocity )
        {
            _startOffset  = offsetAt( _seconds );
            _startSeconds = _seconds;
            _velocity     = velocity;
        }
        _seconds = seconds;
        return offsetAt( seconds );
    }

    float3 CloudClock::offsetAt( const D64 seconds ) const noexcept
    {
        const D64 elapsed = seconds - _startSeconds;
        const auto moved = [elapsed]( const F32 start, const F32 speed ) noexcept
        {
            return to_F32( std::fmod( to_D64( start ) + to_D64( speed ) * elapsed, to_D64( Config::Sky::CLOUD_PATTERN_PERIOD_METRES ) ) );
        };
        return { moved( _startOffset.x, _velocity.x ), moved( _startOffset.y, _velocity.y ), moved( _startOffset.z, _velocity.z ) };
    }
} // namespace Divide
