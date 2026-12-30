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
} // namespace Divide
