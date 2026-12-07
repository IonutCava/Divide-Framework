#pragma once
// Copyright (c) 2026 DIVIDE-Studio

#ifndef DVD_CAMERA_TRAIL_H_
#define DVD_CAMERA_TRAIL_H_

namespace Divide
{
    /// Recent eye positions of one camera, sampled at a fixed interval. Effects that lag behind the camera,
    /// such as grass springing back after it passes, read the trail instead of keeping state per instance.
    struct CameraTrail
    {
        static constexpr U8 SAMPLE_COUNT = Config::Camera::TRAIL_SAMPLE_COUNT;
        static constexpr U64 SAMPLE_INTERVAL_US = Config::Camera::TRAIL_SAMPLE_INTERVAL_US;

        /// Fills every sample with the given eye, so a new or teleported camera starts without a history.
        void reset( const float3& eye, const U64 timeUS, const I64 cameraGUID ) noexcept
        {
            _eyes.fill( eye );
            _latestEye = eye;
            _latestTimeUS = timeUS;
            _newestSampleTimeUS = timeUS;
            _cameraGUID = cameraGUID;
        }

        /// Adds the samples that became due since the last call. Eyes between two calls are interpolated,
        /// so the stored spacing does not depend on the frame rate. A new camera, a long gap, time running backwards
        /// or a jump faster than Config::Camera::TRAIL_TELEPORT_SPEED restarts the trail.
        void record( const float3& eye, const U64 timeUS, const I64 cameraGUID ) noexcept
        {
            if ( cameraGUID != _cameraGUID ||
                 timeUS < _latestTimeUS ||
                 timeUS - _newestSampleTimeUS >= SAMPLE_INTERVAL_US * SAMPLE_COUNT ||
                 isTeleport( eye, timeUS ) )
            {
                reset( eye, timeUS, cameraGUID );
                return;
            }

            const U64 frameStartUS = _latestTimeUS;
            const float3 frameStartEye = _latestEye;
            while ( timeUS - _newestSampleTimeUS >= SAMPLE_INTERVAL_US )
            {
                _newestSampleTimeUS += SAMPLE_INTERVAL_US;
                const F32 t = timeUS > frameStartUS
                    ? to_F32( to_D64( _newestSampleTimeUS - frameStartUS ) / to_D64( timeUS - frameStartUS ) )
                    : 1.f;
                for ( U8 i = SAMPLE_COUNT - 1u; i > 0u; --i )
                {
                    _eyes[i] = _eyes[i - 1u];
                }
                _eyes[0] = Lerp( frameStartEye, eye, t );
            }

            _latestEye = eye;
            _latestTimeUS = timeUS;
        }

        [[nodiscard]] bool isTeleport( const float3& eye, const U64 timeUS ) const noexcept
        {
            const F32 maxDistance = Config::Camera::TRAIL_TELEPORT_MIN_DISTANCE +
                                    Config::Camera::TRAIL_TELEPORT_SPEED * Time::MicrosecondsToSeconds<F32, U64>( timeUS - _latestTimeUS );
            return eye.distanceSquared( _latestEye ) > SQUARED( maxDistance );
        }

        /// Age of a sample at the time of the last record() call. Sample 0 is the newest.
        [[nodiscard]] F32 ageSeconds( const U8 sample ) const noexcept
        {
            return Time::MicrosecondsToSeconds<F32, U64>( (_latestTimeUS - _newestSampleTimeUS) + SAMPLE_INTERVAL_US * sample );
        }

        eastl::array<float3, SAMPLE_COUNT> _eyes{};
        float3 _latestEye{};
        U64 _latestTimeUS = 0u;
        U64 _newestSampleTimeUS = 0u;
        I64 _cameraGUID = -1;
    };
} //namespace Divide

#endif //DVD_CAMERA_TRAIL_H_
