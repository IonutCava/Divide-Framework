// Copyright (c) 2026 DIVIDE-Studio

#include "Headers/CameraAnimator.h"
#include "Headers/Camera.h"
#include "Core/Time/Headers/ApplicationTimer.h"
#include "Core/Headers/LoopTimingData.h"
#include "Platform/Threading/Headers/SharedMutex.h"

#include <cmath>
#include <limits>

namespace Divide
{
    namespace
    {
        enum class RequestType : U8
        {
            PLAY = 0,
            STOP,
            STOP_CAMERA,
            STOP_OWNER,
            STOP_ALL,
            SET_PAUSED,
            SEEK
        };

        struct Request
        {
            CameraTrack_cptr _track;
            CameraPlayOptions _options;
            I64 _cameraGUID{ -1 };
            F32 _seconds{ 0.f };
            CameraPlaybackID _id{ INVALID_CAMERA_PLAYBACK };
            RequestType _type{ RequestType::PLAY };
            bool _paused{ false };
        };

        struct Playback
        {
            CameraPose _startPose;
            vector<float3> _targetPositions;
            CameraTrack_cptr _track;
            CameraPlayOptions _options;
            I64 _cameraGUID{ -1 };
            float2 _depthOfField{ 0.f };
            /// Unscaled microseconds since start; speed is applied once when converting to track time
            U64 _elapsedUS{ 0u };
            CameraPlaybackID _id{ INVALID_CAMERA_PLAYBACK };
            Camera::Mode _previousMode{ Camera::Mode::COUNT };
            /// Channels driven since the start pose was captured, including those of replaced playbacks
            CameraTrackChannel _drivenChannels{ CameraTrackChannel::NONE };
            bool _started{ false };
            bool _paused{ false };
            bool _stopRequested{ false };
            bool _finished{ false };
            bool _visited{ false };
            bool _forceEvaluate{ false };
        };

        moodycamel::ConcurrentQueue<Request> g_requests;
        vector<Playback> g_playbacks;
        /// Reused across Update drains so request batching keeps its high-water capacity
        vector<Request> g_requestBatch;
        /// Guards pending play/stop IDs: Play may note from any thread while Update drains on the main thread
        Mutex g_pendingLock;
        /// Play IDs enqueued but not yet applied (or cancelled). Pending stops are limited to these.
        vector<CameraPlaybackID> g_pendingPlays;
        vector<CameraPlaybackID> g_pendingStops;
        CameraAnimatorStats g_stats{};
        std::atomic<CameraPlaybackID> g_nextPlaybackID{ INVALID_CAMERA_PLAYBACK + 1u };

        void ApplyRequest( Request&& request );
        void ClearPendingPlay( CameraPlaybackID id );
        [[nodiscard]] bool ConsumePendingStop( CameraPlaybackID id );

        void ProcessRequestBatch()
        {
            // Specific Stop(id): cancel matching Play anywhere in the drain.
            // Broad stops (All/Camera/Owner): only cancel Plays that appear before them, so StopAll then Play keeps the new Play.
            const auto playCancelledInBatch = [&]( const size_t playIndex ) noexcept
            {
                const Request& play = g_requestBatch[playIndex];
                for ( size_t i = 0u; i < g_requestBatch.size(); ++i )
                {
                    const Request& request = g_requestBatch[i];
                    if ( request._type == RequestType::STOP && request._id == play._id )
                    {
                        return true;
                    }

                    if ( i <= playIndex )
                    {
                        continue;
                    }

                    if ( request._type == RequestType::STOP_ALL )
                    {
                        return true;
                    }
                    if ( request._type == RequestType::STOP_CAMERA && request._cameraGUID == play._cameraGUID )
                    {
                        return true;
                    }
                    if ( request._type == RequestType::STOP_OWNER && request._options._ownerID == play._options._ownerID )
                    {
                        return true;
                    }
                }

                return false;
            };

            for ( size_t i = 0u; i < g_requestBatch.size(); ++i )
            {
                Request& request = g_requestBatch[i];
                if ( request._type == RequestType::PLAY && playCancelledInBatch( i ) )
                {
                    ClearPendingPlay( request._id );
                    const bool ret = ConsumePendingStop( request._id );
                    DIVIDE_UNUSED( ret );
                    continue;
                }

                ApplyRequest( MOV( request ) );
            }
            g_requestBatch.clear();
        }

        void Enqueue( Request&& request )
        {
            DIVIDE_EXPECTED_CALL( g_requests.enqueue( MOV( request ) ) );
        }

        void NotePendingPlay( const CameraPlaybackID id )
        {
            LockGuard<Mutex> lock( g_pendingLock );
            g_pendingPlays.push_back( id );
        }

        void ClearPendingPlay( const CameraPlaybackID id )
        {
            LockGuard<Mutex> lock( g_pendingLock );
            for ( auto it = g_pendingPlays.begin(); it != g_pendingPlays.end(); ++it )
            {
                if ( *it == id )
                {
                    g_pendingPlays.erase( it );
                    return;
                }
            }
        }

        [[nodiscard]] bool IsPendingPlay( const CameraPlaybackID id )
        {
            LockGuard<Mutex> lock( g_pendingLock );
            for ( const CameraPlaybackID pending : g_pendingPlays )
            {
                if ( pending == id )
                {
                    return true;
                }
            }

            return false;
        }

        [[nodiscard]] const Playback* FindStarted( const I64 cameraGUID ) noexcept
        {
            for ( const Playback& playback : g_playbacks )
            {
                if ( playback._cameraGUID == cameraGUID && playback._started && !playback._finished )
                {
                    return &playback;
                }
            }

            return nullptr;
        }

        [[nodiscard]] Camera* FindCameraByGUID( const I64 cameraGUID ) noexcept
        {
            Camera* found = nullptr;
            Camera::ForEachCamera( [cameraGUID, &found]( Camera& camera )
            {
                if ( camera.getGUID() == cameraGUID )
                {
                    found = &camera;
                }
            } );
            return found;
        }

        void EndPlayback( Camera& camera, Playback& playback ) noexcept;

        void RecordPendingStop( const CameraPlaybackID id )
        {
            if ( id == INVALID_CAMERA_PLAYBACK )
            {
                return;
            }

            LockGuard<Mutex> lock( g_pendingLock );
            for ( const CameraPlaybackID pending : g_pendingStops )
            {
                if ( pending == id )
                {
                    return;
                }
            }

            g_pendingStops.push_back( id );
        }

        [[nodiscard]] bool ConsumePendingStop( const CameraPlaybackID id )
        {
            LockGuard<Mutex> lock( g_pendingLock );
            for ( auto it = g_pendingStops.begin(); it != g_pendingStops.end(); ++it )
            {
                if ( *it == id )
                {
                    g_pendingStops.erase( it );
                    return true;
                }
            }

            return false;
        }

        void StartPlayback( Request&& request )
        {
            ClearPendingPlay( request._id );

            // Stop may have been dequeued before this Play; honour it and skip starting
            if ( ConsumePendingStop( request._id ) )
            {
                return;
            }

            Playback playback{};
            playback._track = MOV( request._track );
            playback._options = request._options;
            playback._cameraGUID = request._cameraGUID;
            playback._id = request._id;
            playback._drivenChannels = playback._track->channels();

            // Every node target starts at the fallback of the first key that aims at it
            const std::span<const CameraRotationKey> rotationKeys = playback._track->rotationKeys();
            playback._targetPositions.resize( playback._track->targetNodes().size(), VECTOR3_ZERO );
            for ( auto it = rotationKeys.rbegin(); it != rotationKeys.rend(); ++it )
            {
                if ( it->_type == CameraRotationKeyType::LOOK_AT_NODE )
                {
                    playback._targetPositions[it->_targetSlot] = it->_target;
                }
            }

            for ( auto it = g_playbacks.begin(); it != g_playbacks.end(); ++it )
            {
                if ( it->_cameraGUID != playback._cameraGUID || it->_finished )
                {
                    continue;
                }

                // Apply a pending Stop before replacing so RESTORE handoff is not lost
                if ( it->_stopRequested && it->_started )
                {
                    if ( Camera* camera = FindCameraByGUID( it->_cameraGUID ) )
                    {
                        EndPlayback( *camera, *it );
                    }
                    else
                    {
                        it->_finished = true;
                    }

                    g_playbacks.erase( it );
                    break;
                }

                if ( it->_started )
                {
                    playback._startPose = it->_startPose;
                    playback._previousMode = it->_previousMode;
                    playback._drivenChannels |= it->_drivenChannels;
                    playback._started = true;
                    // Replacement inherits started state, so force the first sample even while frozen
                    playback._forceEvaluate = true;
                }
                g_playbacks.erase( it );
                break;
            }

            g_playbacks.push_back( MOV( playback ) );
        }

        template<typename Predicate>
        bool RequestStop( Predicate&& predicate )
        {
            bool matched = false;
            for ( Playback& playback : g_playbacks )
            {
                if ( predicate( playback ) )
                {
                    playback._stopRequested = true;
                    matched = true;
                }
            }

            return matched;
        }

        void ApplyRequest( Request&& request )
        {
            switch ( request._type )
            {
                case RequestType::PLAY:
                {
                    StartPlayback( MOV( request ) );
                } break;
                case RequestType::STOP:
                {
                    if ( !RequestStop( [&request]( const Playback& playback ) noexcept { return playback._id == request._id; } ) &&
                         IsPendingPlay( request._id ) )
                    {
                        // Only retain while that Play is still queued; drop stops for finished/unknown IDs
                        RecordPendingStop( request._id );
                    }
                } break;
                case RequestType::STOP_CAMERA:
                {
                    RequestStop( [&request]( const Playback& playback ) noexcept { return playback._cameraGUID == request._cameraGUID; } );
                } break;
                case RequestType::STOP_OWNER:
                {
                    RequestStop( [&request]( const Playback& playback ) noexcept { return playback._options._ownerID == request._options._ownerID; } );
                } break;
                case RequestType::STOP_ALL:
                {
                    RequestStop( []( const Playback& ) noexcept { return true; } );
                } break;
                case RequestType::SET_PAUSED:
                case RequestType::SEEK:
                {
                    for ( Playback& playback : g_playbacks )
                    {
                        if ( playback._id != request._id )
                        {
                            continue;
                        }

                        if ( request._type == RequestType::SET_PAUSED )
                        {
                            playback._paused = request._paused;
                        }
                        else
                        {
                            const F32 seconds = std::max( request._seconds, 0.f );
                            playback._elapsedUS = to_U64( std::llround( to_D64( seconds ) * 1'000'000.0 ) );
                            playback._forceEvaluate = true;
                        }
                    }
                } break;
                default: DIVIDE_UNEXPECTED_CALL();
            }
        }

        void EndPlayback( Camera& camera, Playback& playback ) noexcept
        {
            if ( playback._started )
            {
                if ( playback._options._endAction == CameraEndAction::RESTORE )
                {
                    ApplyCameraPose( camera, playback._startPose, playback._drivenChannels );
                }

                // Someone else may have taken the camera over in the meantime
                if ( camera.mode() == Camera::Mode::SCRIPTED )
                {
                    camera.mode( playback._previousMode );
                }
            }

            playback._finished = true;
        }

        /// Per-Update values shared by every playback; the camera visitor captures only a reference to it so it never allocates
        struct UpdateContext
        {
            U64 _deltaUSSim{ 0u };
            U64 _deltaUSApp{ 0u };
            F32 _renderAlpha{ 0.f };
            bool _simulationPaused{ false };
        };

        [[nodiscard]] U64 SaturatedAdd( const U64 lhs, const U64 rhs ) noexcept
        {
            return rhs > std::numeric_limits<U64>::max() - lhs ? std::numeric_limits<U64>::max() : lhs + rhs;
        }

        void AdvancePlayback( Camera& camera, Playback& playback, const UpdateContext& context )
        {
            playback._visited = true;

            if ( playback._stopRequested )
            {
                EndPlayback( camera, playback );
                return;
            }

            bool firstSample = false;
            if ( !playback._started )
            {
                playback._startPose = CaptureCameraPose( camera );
                playback._previousMode = camera.mode();
                playback._started = true;
                firstSample = true;
                camera.mode( Camera::Mode::SCRIPTED );
            }

            const bool followsPause = camera.followsSimulationPause();
            const bool frozen = playback._paused || (context._simulationPaused && followsPause);
            if ( !frozen )
            {
                playback._elapsedUS = SaturatedAdd( playback._elapsedUS, followsPause ? context._deltaUSSim : context._deltaUSApp );
            }

            // Skip reevaluation while frozen so moved look-at targets cannot drift an already-applied pose
            const bool shouldEvaluate = firstSample || !frozen || playback._forceEvaluate;
            playback._forceEvaluate = false;
            if ( !shouldEvaluate )
            {
                return;
            }

            const D64 speed = to_D64( playback._options._speed );
            const D64 elapsedSeconds = Time::MicrosecondsToSeconds<D64>( playback._elapsedUS ) * speed;

            // Completion is decided from the fixed-tick time alone; the render alpha only moves the evaluated pose
            bool finished = false;
            F32 trackTime = CameraPlaybackTrackTime( elapsedSeconds, playback._track->duration(), playback._options, finished );
            if ( followsPause && !frozen && !firstSample && context._renderAlpha > 0.f )
            {
                const D64 previewSeconds = Time::MicrosecondsToSeconds<D64>( FIXED_UPDATE_RATE_US ) * to_D64( context._renderAlpha ) * speed;
                bool previewFinished = false;
                trackTime = CameraPlaybackTrackTime( elapsedSeconds + previewSeconds, playback._track->duration(), playback._options, previewFinished );
            }

            CameraPose pose = CaptureCameraPose( camera );
            playback._track->evaluate( trackTime, playback._targetPositions, pose );
            ApplyCameraPose( camera, pose, playback._track->channels() );
            playback._depthOfField = pose._depthOfField;

            if ( finished )
            {
                EndPlayback( camera, playback );
            }
        }
    }

    F32 CameraPlaybackTrackTime( const D64 elapsedSeconds, const F32 trackDuration, const CameraPlayOptions& options, bool& finishedOut ) noexcept
    {
        finishedOut = false;

        const D64 playDuration = to_D64( options._duration > 0.f ? options._duration : trackDuration );
        if ( !(playDuration > 0.0) || !std::isfinite( playDuration ) )
        {
            finishedOut = true;
            return 0.f;
        }

        D64 elapsed = elapsedSeconds;
        if ( !(elapsed >= 0.0) )
        {
            elapsed = 0.0;
        }
        else if ( !std::isfinite( elapsed ) )
        {
            elapsed = std::numeric_limits<D64>::max();
        }

        D64 playTime = elapsed;
        switch ( options._mode )
        {
            case CameraPlayMode::LOOP:
            {
                playTime = std::fmod( elapsed, playDuration );
            } break;
            case CameraPlayMode::PING_PONG:
            {
                const D64 cycleTime = std::fmod( elapsed, 2.0 * playDuration );
                playTime = cycleTime <= playDuration ? cycleTime : 2.0 * playDuration - cycleTime;
            } break;
            case CameraPlayMode::ONCE:
            case CameraPlayMode::COUNT:
            default:
            {
                if ( elapsed >= playDuration )
                {
                    finishedOut = true;
                    playTime = playDuration;
                }
            } break;
        }

        // A track with all its keys at time zero holds that pose for the requested duration
        return trackDuration > 0.f ? to_F32( playTime * (to_D64( trackDuration ) / playDuration) ) : 0.f;
    }

    CameraPose CaptureCameraPose( const Camera& camera ) noexcept
    {
        const CameraSnapshot& snapshot = camera.snapshot();

        CameraPose pose{};
        pose._orientation = snapshot._orientation;
        pose._eye = snapshot._eye;
        pose._zPlanes = snapshot._zPlanes;
        pose._fov = snapshot._fov;
        return pose;
    }

    void ApplyCameraPose( Camera& camera, const CameraPose& pose, const CameraTrackChannel channels ) noexcept
    {
        if ( HasChannel( channels, CameraTrackChannel::EYE ) )
        {
            camera.setEye( pose._eye );
        }
        if ( HasChannel( channels, CameraTrackChannel::ROTATION ) )
        {
            camera.setOrientation( pose._orientation );
        }
        if ( HasChannel( channels, CameraTrackChannel::FOV ) )
        {
            camera.setVerticalFoV( pose._fov );
        }
        if ( HasChannel( channels, CameraTrackChannel::CLIP_PLANES ) )
        {
            camera.setZPlanes( pose._zPlanes );
        }
    }

    CameraPlaybackID CameraAnimator::Play( const Camera& camera, CameraTrack_cptr track, const CameraPlayOptions& options )
    {
        if ( track == nullptr || track->empty() )
        {
            return INVALID_CAMERA_PLAYBACK;
        }

        if ( !std::isfinite( options._speed ) || !std::isfinite( options._duration ) )
        {
            Console::errorfn( "CameraAnimator::Play rejected: non-finite speed ({}) or duration ({})", options._speed, options._duration );
            return INVALID_CAMERA_PLAYBACK;
        }

        CameraPlayOptions sanitized = options;
        if ( sanitized._speed > MAX_SPEED )
        {
            Console::warnfn( "CameraAnimator::Play clamped speed {} to {}", sanitized._speed, MAX_SPEED );
            sanitized._speed = MAX_SPEED;
        }
        if ( sanitized._duration > CameraTrack::MAX_KEY_TIME )
        {
            Console::warnfn( "CameraAnimator::Play clamped duration {} to {}", sanitized._duration, CameraTrack::MAX_KEY_TIME );
            sanitized._duration = CameraTrack::MAX_KEY_TIME;
        }
        sanitized._speed = std::max( sanitized._speed, 0.f );

        CameraPlaybackID id = g_nextPlaybackID.fetch_add( 1u, std::memory_order_relaxed );
        if ( id == INVALID_CAMERA_PLAYBACK )
        {
            id = g_nextPlaybackID.fetch_add( 1u, std::memory_order_relaxed );
        }

        NotePendingPlay( id );
        Enqueue( Request
        {
            ._track = MOV( track ),
            ._options = sanitized,
            ._cameraGUID = camera.getGUID(),
            ._id = id,
            ._type = RequestType::PLAY
        } );

        return id;
    }

    void CameraAnimator::Stop( const CameraPlaybackID id )
    {
        Enqueue( Request{ ._id = id, ._type = RequestType::STOP } );
    }

    void CameraAnimator::StopCamera( const Camera& camera )
    {
        Enqueue( Request{ ._cameraGUID = camera.getGUID(), ._type = RequestType::STOP_CAMERA } );
    }

    void CameraAnimator::StopOwner( const U32 ownerID )
    {
        Enqueue( Request{ ._options = { ._ownerID = ownerID }, ._type = RequestType::STOP_OWNER } );
    }

    void CameraAnimator::StopAll()
    {
        Enqueue( Request{ ._type = RequestType::STOP_ALL } );
    }

    void CameraAnimator::SetPaused( const CameraPlaybackID id, const bool paused )
    {
        Enqueue( Request{ ._id = id, ._type = RequestType::SET_PAUSED, ._paused = paused } );
    }

    void CameraAnimator::Seek( const CameraPlaybackID id, const F32 seconds )
    {
        if ( !std::isfinite( seconds ) )
        {
            Console::errorfn( "CameraAnimator::Seek rejected: non-finite seconds ({})", seconds );
            return;
        }

        F32 bounded = std::max( seconds, 0.f );
        if ( bounded > CameraTrack::MAX_KEY_TIME )
        {
            Console::warnfn( "CameraAnimator::Seek clamped {} seconds to {}", seconds, CameraTrack::MAX_KEY_TIME );
            bounded = CameraTrack::MAX_KEY_TIME;
        }

        Enqueue( Request{ ._seconds = bounded, ._id = id, ._type = RequestType::SEEK } );
    }

    void CameraAnimator::Update( const U64 deltaTimeUSSim, const U64 deltaTimeUSApp, const bool simulationPaused, const CameraTargetResolver& targetResolver, const F32 simRenderAlpha )
    {
        PROFILE_SCOPE_AUTO( Profiler::Category::GameLogic );

        const D64 updateStartUS = Time::App::ElapsedMicroseconds();
        CameraAnimatorStats stats{};

        // Drain into retained storage so a matching Stop(id) cancels Play without per-frame heap traffic
        g_requestBatch.clear();
        {
            Request request{};
            while ( g_requests.try_dequeue( request ) )
            {
                g_requestBatch.emplace_back( MOV( request ) );
                request = {};
            }
        }
        ProcessRequestBatch();

        if ( !g_playbacks.empty() )
        {
            // Resolved before taking the camera pool lock so that scene graph lookups never nest inside it
            if ( targetResolver )
            {
                for ( Playback& playback : g_playbacks )
                {
                    // Slot count is fixed at StartPlayback; a mutated shared track must not write past it
                    const std::span<const I64> targetNodes = playback._track->targetNodes();
                    const size_t slotCount = std::min( targetNodes.size(), playback._targetPositions.size() );
                    for ( size_t i = 0u; i < slotCount; ++i )
                    {
                        float3 position{};
                        if ( targetResolver( targetNodes[i], position ) )
                        {
                            playback._targetPositions[i] = position;
                            ++stats._lookAtNodesResolved;
                        }
                        else
                        {
                            ++stats._lookAtNodesMissing;
                        }
                    }
                }
            }

            for ( Playback& playback : g_playbacks )
            {
                playback._visited = false;
            }

            // Non-finite alpha previews nothing; the value is clamped rather than logged because it arrives every frame
            const UpdateContext context
            {
                ._deltaUSSim = deltaTimeUSSim,
                ._deltaUSApp = deltaTimeUSApp,
                ._renderAlpha = std::isfinite( simRenderAlpha ) ? std::clamp( simRenderAlpha, 0.f, 1.f ) : 0.f,
                ._simulationPaused = simulationPaused
            };

            const auto visitor = [&context]( Camera& camera )
            {
                const I64 cameraGUID = camera.getGUID();
                for ( Playback& playback : g_playbacks )
                {
                    if ( playback._cameraGUID == cameraGUID && !playback._finished )
                    {
                        AdvancePlayback( camera, playback, context );
                    }
                }
            };
            Camera::ForEachCamera( visitor );

            erase_if( g_playbacks, []( const Playback& playback ) noexcept
            {
                return playback._finished || !playback._visited;
            } );
        }

        for ( const Playback& playback : g_playbacks )
        {
            if ( playback._started && !playback._finished )
            {
                ++stats._activePlaybacks;
            }
        }
        stats._lastUpdateUS = to_U64( Time::App::ElapsedMicroseconds() - updateStartUS );
        g_stats = stats;
    }

    CameraPlaybackID CameraAnimator::InjectStopPlayDrainOrder( const Camera& camera,
                                                               CameraTrack_cptr track,
                                                               const CameraPlayOptions& options,
                                                               const bool stopBeforePlay )
    {
        if ( track == nullptr || track->empty() )
        {
            return INVALID_CAMERA_PLAYBACK;
        }

        CameraPlaybackID id = g_nextPlaybackID.fetch_add( 1u, std::memory_order_relaxed );
        if ( id == INVALID_CAMERA_PLAYBACK )
        {
            id = g_nextPlaybackID.fetch_add( 1u, std::memory_order_relaxed );
        }

        NotePendingPlay( id );

        Request play{
            ._track = MOV( track ),
            ._options = options,
            ._cameraGUID = camera.getGUID(),
            ._id = id,
            ._type = RequestType::PLAY
        };
        Request stop{ ._id = id, ._type = RequestType::STOP };

        g_requestBatch.clear();
        if ( stopBeforePlay )
        {
            g_requestBatch.emplace_back( MOV( stop ) );
            g_requestBatch.emplace_back( MOV( play ) );
        }
        else
        {
            g_requestBatch.emplace_back( MOV( play ) );
            g_requestBatch.emplace_back( MOV( stop ) );
        }
        ProcessRequestBatch();
        return id;
    }

    void CameraAnimator::ResetCamera( Camera& camera )
    {
        const I64 cameraGUID = camera.getGUID();

        // Queued work for this camera is cancelled, so a Play requested before the reset cannot start after it and a
        // queued Stop cannot run a RESTORE end action. Other cameras' requests are applied now, in queue order, exactly
        // as the next Update would apply them; putting them back in the queue could reorder them behind newer requests.
        g_requestBatch.clear();
        {
            Request request{};
            while ( g_requests.try_dequeue( request ) )
            {
                g_requestBatch.emplace_back( MOV( request ) );
                request = {};
            }
        }
        erase_if( g_requestBatch,
                  [cameraGUID]( const Request& request )
                  {
                      if ( request._type == RequestType::PLAY && request._cameraGUID == cameraGUID )
                      {
                          ClearPendingPlay( request._id );
                          const bool ret = ConsumePendingStop( request._id );
                          DIVIDE_UNUSED( ret );
                          return true;
                      }
                      return request._type == RequestType::STOP_CAMERA && request._cameraGUID == cameraGUID;
                  } );
        ProcessRequestBatch();

        erase_if( g_playbacks,
                  [&camera, cameraGUID]( const Playback& playback )
                  {
                      if ( playback._cameraGUID != cameraGUID )
                      {
                          return false;
                      }

            // The caller owns the pose, so the end action is skipped; only the camera mode is handed back
            if ( playback._started && camera.mode() == Camera::Mode::SCRIPTED )
            {
                camera.mode( playback._previousMode );
            }
            return true;
        } );
    }

    void CameraAnimator::Reset()
    {
        Request request{};
        while ( g_requests.try_dequeue( request ) )
        {
            request = {};
        }
        g_playbacks.clear();
        g_requestBatch.clear();
        {
            LockGuard<Mutex> lock( g_pendingLock );
            g_pendingPlays.clear();
            g_pendingStops.clear();
        }
        g_stats = {};
    }

    bool CameraAnimator::IsPlaying( const CameraPlaybackID id ) noexcept
    {
        for ( const Playback& playback : g_playbacks )
        {
            if ( playback._id == id && !playback._finished )
            {
                return true;
            }
        }

        return false;
    }

    bool CameraAnimator::IsDriving( const Camera& camera ) noexcept
    {
        return FindStarted( camera.getGUID() ) != nullptr;
    }

    bool CameraAnimator::OwnerHasPlaybacks( const U32 ownerID ) noexcept
    {
        for ( const Playback& playback : g_playbacks )
        {
            if ( playback._options._ownerID == ownerID && !playback._finished )
            {
                return true;
            }
        }

        return false;
    }

    bool CameraAnimator::GetPrePlaybackPose( const Camera& camera, CameraPose& poseOut ) noexcept
    {
        const Playback* playback = FindStarted( camera.getGUID() );
        if ( playback == nullptr )
        {
            return false;
        }

        poseOut = playback->_startPose;
        return true;
    }

    bool CameraAnimator::GetDepthOfField( const Camera& camera, float2& focalDepthAndApertureOut ) noexcept
    {
        const Playback* playback = FindStarted( camera.getGUID() );
        if ( playback == nullptr || !HasChannel( playback->_track->channels(), CameraTrackChannel::DEPTH_OF_FIELD ) )
        {
            return false;
        }

        focalDepthAndApertureOut = playback->_depthOfField;
        return true;
    }

    CameraAnimatorStats CameraAnimator::Stats() noexcept
    {
        return g_stats;
    }

} //namespace Divide
