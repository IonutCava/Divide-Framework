// Copyright (c) 2026 DIVIDE-Studio
#pragma once
#ifndef DVD_CLOUD_DRIFT_H_
#define DVD_CLOUD_DRIFT_H_

#include "Core/Math/Headers/MathVectors.h"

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

    /// Advances the coverage by one step. It stops at a bound and turns around there. Coverage that starts outside the
    /// range moves back into it instead of jumping.
    [[nodiscard]] F32 DriftCloudCoverage( F32 coverage, const CloudDrift& drift, bool& increasing, F32 deltaSeconds ) noexcept;

    /// The coverage of a drift that leaves its lower bound at 0 seconds, and which way DriftCloudCoverage carries it on
    [[nodiscard]] F32 CloudCoverageAt( const CloudDrift& drift, D64 seconds, bool& increasingOut ) noexcept;

    /// Where the clouds are at a given time. This depends only on the time while their velocity stays the same. If it changes,
    /// they go on from where they last were.
    class CloudClock
    {
      public:
        /// Metres the clouds have moved since 0 seconds, less whole repeats of their pattern. The velocity is in metres per second.
        [[nodiscard]] float3 update( D64 seconds, const float3& velocity ) noexcept;

      private:
        [[nodiscard]] float3 offsetAt( D64 seconds ) const noexcept;

      private:
        D64 _seconds = 0.0;
        D64 _startSeconds = 0.0; ///< When the clouds took on their present velocity
        float3 _startOffset{ VECTOR3_ZERO };
        float3 _velocity{ VECTOR3_ZERO };
    };
} // namespace Divide

#endif // DVD_CLOUD_DRIFT_H_
