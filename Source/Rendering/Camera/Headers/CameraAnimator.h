#pragma once
// Copyright (c) 2026 DIVIDE-Studio

#include "CameraTrack.h"

namespace Divide
{
    class Camera;

    enum class CameraPlayMode : U8
    {
        ONCE = 0,
        LOOP,
        PING_PONG,
        COUNT
    };

    enum class CameraEndAction : U8
    {
        /// Keep the last applied pose (the track endpoint only if playback reached it)
        HOLD = 0,
        /// Return the camera to the pose it had before the playback started
        RESTORE,
        COUNT
    };

    struct CameraPlayOptions
    {
        /// Seconds one pass over the whole track takes. Zero plays the track at its own duration.
        F32 _duration{ 0.f };
        F32 _speed{ 1.f };
        /// Identifies who started the playback (a script, the editor preview, ...) so its playbacks can be stopped together
        U32 _ownerID{ 0u };
        CameraPlayMode _mode{ CameraPlayMode::ONCE };
        CameraEndAction _endAction{ CameraEndAction::HOLD };
    };

    using CameraPlaybackID = U32;
    constexpr CameraPlaybackID INVALID_CAMERA_PLAYBACK = 0u;

    /// Smoke-readable counters from the last Update. Callers may copy them; Update overwrites the live values.
    struct CameraAnimatorStats
    {
        U64 _lastUpdateUS{ 0u };
        U32 _activePlaybacks{ 0u };
        U32 _lookAtNodesResolved{ 0u };
        U32 _lookAtNodesMissing{ 0u };
    };

    /// Writes the world position a LOOK_AT_NODE key should aim at for the specified node GUID. Returns false if the node no longer exists.
    using CameraTargetResolver = DELEGATE<bool, I64, float3&>;

    /// Maps the seconds since a playback started to a time on the track. finishedOut is set once a ONCE playback reaches its end.
    /// The mapping runs in D64 so long loops keep their phase; only the bounded result is a F32.
    [[nodiscard]] F32 CameraPlaybackTrackTime( D64 elapsedSeconds, F32 trackDuration, const CameraPlayOptions& options, bool& finishedOut ) noexcept;
    /// Eye, orientation, FoV and clip planes. Depth of field is not a camera property, so it keeps its defaults.
    [[nodiscard]] CameraPose CaptureCameraPose( const Camera& camera ) noexcept;
    /// Depth of field is applied by the owner of the PostFX settings; see CameraAnimator::GetDepthOfField
    void ApplyCameraPose( Camera& camera, const CameraPose& pose, CameraTrackChannel channels ) noexcept;

    namespace Attorney
    {
        class CameraAnimatorTests;
    }

    /// Drives pooled cameras with CameraTrack playbacks, one playback per camera.
    /// Requests may come from any thread and are applied by the next Update.
    /// Update and the queries run on the main thread; the queries reflect the last Update.
    class CameraAnimator
    {
        friend class Attorney::CameraAnimatorTests;

      public:
        /// Upper bound for CameraPlayOptions::_speed. Larger finite speeds are clamped and logged; non-finite speeds are rejected.
        static constexpr F32 MAX_SPEED = 1000.f;

        /// Replaces any playback already driving the camera. The camera's pre-playback pose and mode carry over to the new one.
        /// Returns INVALID_CAMERA_PLAYBACK for an empty track or a non-finite speed or duration (logged).
        /// The track must remain immutable until every playback referencing it has ended.
        static CameraPlaybackID Play( const Camera& camera, CameraTrack_cptr track, const CameraPlayOptions& options = {} );
        /// Stopping applies the playback's end action and hands the camera back
        static void Stop( CameraPlaybackID id );
        static void StopCamera( const Camera& camera );
        static void StopOwner( U32 ownerID );
        static void StopAll();
        static void SetPaused( CameraPlaybackID id, bool paused );
        /// Jumps to the specified number of seconds since the playback started.
        /// Negative values clamp to zero, values above CameraTrack::MAX_KEY_TIME are clamped (logged) and non-finite values are rejected (logged).
        static void Seek( CameraPlaybackID id, F32 seconds );

        /// Applies queued requests, advances playbacks and writes cameras.
        /// Cameras with followsSimulationPause advance by deltaTimeUSSim (fixed ticks); others use deltaTimeUSApp.
        /// While the simulation is paused, pause-following cameras keep their current pose.
        /// simRenderAlpha is the fraction [0, 1] of a fixed tick rendered ahead of the last tick. It offsets only the evaluated pose of
        /// unpaused, unfrozen pause-following playbacks and never advances playback time or decides completion.
        static void Update( U64 deltaTimeUSSim, U64 deltaTimeUSApp, bool simulationPaused, const CameraTargetResolver& targetResolver, F32 simRenderAlpha = 0.f );
        /// Main thread only. Cancels the camera's queued requests and keeps the other queued requests for the next Update, then drops
        /// the camera's playbacks immediately without applying their end action (the caller restores the pose) and hands back the camera
        /// mode. Other cameras' playbacks keep running.
        static void ResetCamera( Camera& camera );
        /// Drops every playback and queued request without touching any camera
        static void Reset();

        [[nodiscard]] static bool IsPlaying( CameraPlaybackID id ) noexcept;
        [[nodiscard]] static bool IsDriving( const Camera& camera ) noexcept;
        [[nodiscard]] static bool OwnerHasPlaybacks( U32 ownerID ) noexcept;
        /// The pose the camera had before the playbacks driving it started. Saves use it so they don't store a mid-flight pose.
        [[nodiscard]] static bool GetPrePlaybackPose( const Camera& camera, CameraPose& poseOut ) noexcept;
        /// Focal depth (x, metres) and aperture (y, f-number) for a camera driven by a track with a depth-of-field channel
        [[nodiscard]] static bool GetDepthOfField( const Camera& camera, float2& focalDepthAndApertureOut ) noexcept;
        [[nodiscard]] static CameraAnimatorStats Stats() noexcept;

      private:
        /// Test seam: apply a Stop+Play pair in a fixed drain order (bypasses ConcurrentQueue)
        [[nodiscard]] static CameraPlaybackID InjectStopPlayDrainOrder( const Camera& camera,
                                                                       CameraTrack_cptr track,
                                                                       const CameraPlayOptions& options,
                                                                       bool stopBeforePlay );
    };

    namespace Attorney
    {
        class CameraAnimatorTests
        {
          public:
            [[nodiscard]] static CameraPlaybackID injectStopPlayDrainOrder( const Camera& camera,
                                                                            CameraTrack_cptr track,
                                                                            const CameraPlayOptions& options,
                                                                            const bool stopBeforePlay )
            {
                return CameraAnimator::InjectStopPlayDrainOrder( camera, MOV( track ), options, stopBeforePlay );
            }
        };
    }

} //namespace Divide
