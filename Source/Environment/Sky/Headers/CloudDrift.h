// Copyright (c) 2026 DIVIDE-Studio
#pragma once
#ifndef DVD_CLOUD_DRIFT_H_
#define DVD_CLOUD_DRIFT_H_

namespace Divide
{
    namespace XML
    {
        class Node;
    }

    /// A scene's slow weather change: cloud coverage moves back and forth between two bounds at a fixed rate.
    /// A rate of zero keeps the coverage the sky was given.
    struct CloudDrift
    {
        F32 _coveragePerSecond = Config::DayNight::CLOUD_DRIFT_COVERAGE_PER_SECOND;
        F32 _minCoverage = Config::DayNight::CLOUD_DRIFT_MIN_COVERAGE;
        F32 _maxCoverage = Config::DayNight::CLOUD_DRIFT_MAX_COVERAGE;

        bool operator==( const CloudDrift& ) const = default;
    };

    /// Reads `<dayNight><clouds driftPerSecond="" minCoverage="" maxCoverage="" />`. Missing or invalid values keep the defaults.
    [[nodiscard]] CloudDrift LoadCloudDrift( const XML::Node& sceneTree );
    void SaveCloudDrift( const XML::Node& sceneTree, const CloudDrift& drift );

    /// Advances the coverage by one step. It turns around once it is past a bound, so coverage that starts outside the
    /// range moves back into it instead of jumping.
    [[nodiscard]] F32 DriftCloudCoverage( F32 coverage, const CloudDrift& drift, bool& increasing, F32 deltaSeconds ) noexcept;
} // namespace Divide

#endif // DVD_CLOUD_DRIFT_H_
