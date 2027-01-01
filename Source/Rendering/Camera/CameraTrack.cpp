// Copyright (c) 2026 DIVIDE-Studio

#include "Headers/CameraTrack.h"
#include "Headers/Camera.h"

#include <cmath>
#include <limits>

namespace Divide
{
    namespace
    {
        constexpr F32 g_minFoV = 1.f;
        constexpr F32 g_maxFoV = 179.f;
        constexpr F32 g_minClipRange = 0.01f;
        /// Finite far-plane cap so nextafter / large keys cannot produce an infinite projection range
        constexpr F32 g_maxFarPlane = 1.0e9f;
        constexpr F32 g_gimbalThreshold = 1e-5f;

        [[nodiscard]] F32 SanitizeTime( const F32 time ) noexcept
        {
            // Written as a negated comparison so that NaN also maps to zero
            if ( !(time >= 0.f) )
            {
                return 0.f;
            }

            return std::min( time, CameraTrack::MAX_KEY_TIME );
        }

        template<typename Key>
        void InsertSorted( vector<Key>& keys, Key&& key )
        {
            const auto it = eastl::upper_bound( keys.begin(), keys.end(), key._time, []( const F32 time, const Key& entry ) noexcept
            {
                return time < entry._time;
            } );
            keys.insert( it, MOV( key ) );
        }

        // quatf::normalize() uses an approximate reciprocal square root, which is too coarse for interpolated camera rotations
        [[nodiscard]] quatf NormalizedExact( const quatf& orientation ) noexcept
        {
            const F32 lengthSquared = orientation.magnituteSQ();
            if ( lengthSquared < EPSILON_F32 || std::abs( lengthSquared - 1.f ) <= 1e-6f )
            {
                return orientation;
            }

            return orientation / std::sqrt( lengthSquared );
        }

        struct Segment
        {
            size_t _from{ 0u };
            size_t _to{ 0u };
            F32 _progress{ 1.f };
        };

        template<typename Key>
        [[nodiscard]] Segment FindSegment( const std::span<const Key> keys, const F32 time ) noexcept
        {
            const auto it = std::upper_bound( keys.begin(), keys.end(), time, []( const F32 value, const Key& key ) noexcept
            {
                return value < key._time;
            } );

            if ( it == keys.begin() )
            {
                return {};
            }

            if ( it == keys.end() )
            {
                const size_t last = keys.size() - 1u;
                return { last, last, 1.f };
            }

            const size_t to = to_size( it - keys.begin() );
            const size_t from = to - 1u;
            // upper_bound guarantees keys[from]._time <= time < keys[to]._time
            return { from, to, (time - keys[from]._time) / (keys[to]._time - keys[from]._time) };
        }

        template<typename T>
        [[nodiscard]] T EvaluateLinear( const std::span<const CameraKey<T>> keys, const F32 time ) noexcept
        {
            const Segment segment = FindSegment( keys, time );
            if ( segment._from == segment._to )
            {
                return keys[segment._to]._value;
            }

            return Lerp( keys[segment._from]._value, keys[segment._to]._value, Ease( keys[segment._to]._ease, segment._progress ) );
        }

        [[nodiscard]] F32 EvaluateFoV( const std::span<const CameraKey<Angle::DEGREES_F>> keys, const F32 time ) noexcept
        {
            const Segment segment = FindSegment( keys, time );
            const F32 to = keys[segment._to]._value;
            if ( segment._from == segment._to )
            {
                return to;
            }

            const F32 from = keys[segment._from]._value;
            return Lerp( from, to, Ease( keys[segment._to]._ease, segment._progress ) );
        }

        [[nodiscard]] float3 EvaluateEye( const std::span<const CameraKey<float3>> keys, const CameraPath path, const F32 time ) noexcept
        {
            const Segment segment = FindSegment( keys, time );
            const CameraKey<float3>& to = keys[segment._to];
            if ( segment._from == segment._to )
            {
                return to._value;
            }

            const CameraKey<float3>& from = keys[segment._from];
            const F32 eased = Ease( to._ease, segment._progress );
            if ( path != CameraPath::CATMULL_ROM )
            {
                return Lerp( from._value, to._value, eased );
            }

            const float3& p1 = from._value;
            const float3& p2 = to._value;
            // The first and last segments, and segments next to a cut, get a phantom neighbour mirrored through their end key
            const bool hasPredecessor = segment._from > 0u && keys[segment._from - 1u]._time < from._time;
            const bool hasSuccessor = segment._to + 1u < keys.size() && keys[segment._to + 1u]._time > to._time;
            const float3 p0 = hasPredecessor ? keys[segment._from - 1u]._value : p1 * 2.f - p2;
            const float3 p3 = hasSuccessor ? keys[segment._to + 1u]._value : p2 * 2.f - p1;

            return CatmullRom( p0, p1, p2, p3, eased );
        }

        struct RotationContext
        {
            quatf _fallbackOrientation;
            std::span<const float3> _nodeTargets;
            vec3<Angle::DEGREES_F> _fallbackEuler;
            float3 _eye;
        };

        [[nodiscard]] bool LookAtYawPitch( const float3& eye, const float3& target, const F32 fallbackYaw, F32& yawOut, F32& pitchOut ) noexcept
        {
            const float3 direction = target - eye;
            const F32 length = direction.length();
            if ( length < EPSILON_F32 )
            {
                return false;
            }

            const float3 forward = direction / length;
            const F32 horizontal = std::sqrt( forward.x * forward.x + forward.z * forward.z );

            // CameraOrientation looks along ( sin(yaw) cos(pitch), -sin(pitch), -cos(yaw) cos(pitch) )
            pitchOut = Angle::to_DEGREES( Angle::RADIANS_F( std::atan2( -forward.y, horizontal ) ) );
            yawOut = horizontal < EPSILON_F32 ? fallbackYaw
                                              : F32{ Angle::to_DEGREES( Angle::RADIANS_F( std::atan2( forward.x, -forward.z ) ) ) };
            return true;
        }

        [[nodiscard]] const float3& KeyTarget( const CameraRotationKey& key, const std::span<const float3> nodeTargets ) noexcept
        {
            if ( key._type == CameraRotationKeyType::LOOK_AT_NODE && key._targetSlot < nodeTargets.size() )
            {
                return nodeTargets[key._targetSlot];
            }

            return key._target;
        }

        [[nodiscard]] vec3<Angle::DEGREES_F> KeyEuler( const CameraRotationKey& key, const RotationContext& context ) noexcept
        {
            if ( key._type == CameraRotationKeyType::EULER )
            {
                return key._euler;
            }

            F32 yaw = 0.f;
            F32 pitch = 0.f;
            if ( !LookAtYawPitch( context._eye, KeyTarget( key, context._nodeTargets ), context._fallbackEuler.yaw, yaw, pitch ) )
            {
                return context._fallbackEuler;
            }

            vec3<Angle::DEGREES_F> euler{};
            euler.yaw = yaw;
            euler.pitch = pitch;
            euler.roll = key._euler.roll;
            return euler;
        }

        [[nodiscard]] quatf KeyOrientation( const CameraRotationKey& key, const RotationContext& context ) noexcept
        {
            if ( key._type == CameraRotationKeyType::EULER )
            {
                return key._orientation;
            }

            F32 yaw = 0.f;
            F32 pitch = 0.f;
            if ( !LookAtYawPitch( context._eye, KeyTarget( key, context._nodeTargets ), context._fallbackEuler.yaw, yaw, pitch ) )
            {
                return context._fallbackOrientation;
            }

            return CameraOrientation( yaw, pitch, key._euler.roll );
        }

        [[nodiscard]] quatf EvaluateRotation( const std::span<const CameraRotationKey> keys, const F32 time, const RotationContext& context ) noexcept
        {
            const Segment segment = FindSegment( keys, time );
            const CameraRotationKey& to = keys[segment._to];
            if ( segment._from == segment._to )
            {
                return KeyOrientation( to, context );
            }

            const CameraRotationKey& from = keys[segment._from];
            const F32 eased = Ease( to._ease, segment._progress );

            quatf orientation;
            if ( to._spin )
            {
                const vec3<Angle::DEGREES_F> fromEuler = KeyEuler( from, context );
                const vec3<Angle::DEGREES_F> toEuler = KeyEuler( to, context );
                const auto lerpAngle = [eased]( const F32 from, const F32 to ) noexcept
                {
                    return from + (to - from) * eased;
                };
                orientation = CameraOrientation( lerpAngle( fromEuler.yaw, toEuler.yaw ),
                                                 lerpAngle( fromEuler.pitch, toEuler.pitch ),
                                                 lerpAngle( fromEuler.roll, toEuler.roll ) );
            }
            else
            {
                orientation = Slerp( KeyOrientation( from, context ), KeyOrientation( to, context ), eased );
            }

            return NormalizedExact( orientation );
        }
    }

    namespace TypeUtil
    {
        const char* CameraPathToString( const CameraPath path ) noexcept
        {
            return Names::cameraPath[to_base( path )];
        }

        CameraPath StringToCameraPath( const std::string_view name ) noexcept
        {
            for ( U8 i = 0u; i < to_U8( CameraPath::COUNT ); ++i )
            {
                if ( name == Names::cameraPath[i] )
                {
                    return static_cast<CameraPath>(i);
                }
            }

            return CameraPath::COUNT;
        }
    }

    quatf CameraOrientation( const Angle::DEGREES_F yaw, const Angle::DEGREES_F pitch, const Angle::DEGREES_F roll ) noexcept
    {
        const F32 halfYaw = Angle::to_RADIANS( yaw ) * 0.5f;
        const F32 halfPitch = Angle::to_RADIANS( pitch ) * 0.5f;
        const F32 halfRoll = Angle::to_RADIANS( roll ) * 0.5f;

        const F32 cy = std::cos( halfYaw );
        const F32 sy = std::sin( halfYaw );
        const F32 cx = std::cos( halfPitch );
        const F32 sx = std::sin( halfPitch );
        const F32 cz = std::cos( halfRoll );
        const F32 sz = std::sin( halfRoll );

        // The engine's view matrix rotates by R(orientation), so this is the world-to-camera rotation
        // roll (Z) * pitch (X) * yaw (Y) as an expanded Hamilton product. The camera then turns by yaw about world up,
        // tilts by pitch about its right axis and banks by roll about its view axis.
        return quatf( cz * cy * sx - sz * cx * sy,
                      cz * cx * sy + sz * cy * sx,
                      cz * sx * sy + cx * cy * sz,
                      cx * cy * cz - sx * sy * sz );
    }

    quatf CameraOrientation( const vec3<Angle::DEGREES_F>& euler ) noexcept
    {
        return CameraOrientation( euler.yaw, euler.pitch, euler.roll );
    }

    vec3<Angle::DEGREES_F> CameraEuler( const quatf& orientation ) noexcept
    {
        const F32 x = orientation.X();
        const F32 y = orientation.Y();
        const F32 z = orientation.Z();
        const F32 w = orientation.W();
        const F32 xx = x * x;
        const F32 yy = y * y;
        const F32 zz = z * z;
        const F32 ww = w * w;
        const F32 lengthSquared = xx + yy + zz + ww;

        vec3<Angle::DEGREES_F> euler{};
        if ( lengthSquared < EPSILON_F32 )
        {
            return euler;
        }

        // Rotation matrix terms of roll * pitch * yaw, all scaled by the squared length
        const F32 rollY    = 2.f * (w * z - x * y);
        const F32 rollX    = ww - xx + yy - zz;
        const F32 cosPitch = std::hypot( rollX, rollY );

        // Straight up or down, yaw and roll turn around the same axis, so yaw takes all of it
        const bool gimbalLock = cosPitch < g_gimbalThreshold * lengthSquared;
        const F32 roll  = gimbalLock ? 0.f : std::atan2( rollY, rollX );
        const F32 pitch = std::atan2( 2.f * (y * z + w * x), cosPitch );

        // Measured after undoing the roll, so an imprecise roll near a quarter turn cannot change the rotation
        const F32 sinRoll = std::sin( roll );
        const F32 cosRoll = std::cos( roll );
        const F32 yaw = std::atan2( 2.f * (cosRoll * (x * z + w * y) + sinRoll * (y * z - w * x)),
                                    cosRoll * (ww + xx - yy - zz) + 2.f * sinRoll * (x * y + w * z) );

        euler.yaw = Angle::to_DEGREES( Angle::RADIANS_F( yaw ) );
        euler.pitch = Angle::to_DEGREES( Angle::RADIANS_F( pitch ) );
        euler.roll = Angle::to_DEGREES( Angle::RADIANS_F( roll ) );
        return euler;
    }

    void CameraTrack::addKey( const F32 time, const float3& eye, const vec3<Angle::DEGREES_F>& euler, const Angle::DEGREES_F verticalFoV, const EaseCurve& ease )
    {
        addEyeKey( time, eye, ease );
        addRotationKey( time, euler, ease );
        addFoVKey( time, verticalFoV, ease );
    }

    void CameraTrack::addEyeKey( const F32 time, const float3& eye, const EaseCurve& ease )
    {
        CameraKey<float3> key{ ._ease = ease, ._value = eye, ._time = SanitizeTime( time ) };
        _duration = std::max( _duration, key._time );
        InsertSorted( _eyeKeys, MOV( key ) );
    }

    void CameraTrack::addRotationKey( const F32 time, const vec3<Angle::DEGREES_F>& euler, const EaseCurve& ease )
    {
        CameraRotationKey key{};
        key._orientation = CameraOrientation( euler );
        key._ease = ease;
        key._euler = euler;
        key._time = SanitizeTime( time );
        addRotationKeyInternal( MOV( key ) );
    }

    void CameraTrack::addSpinKey( const F32 time, const vec3<Angle::DEGREES_F>& euler, const EaseCurve& ease )
    {
        CameraRotationKey key{};
        key._orientation = CameraOrientation( euler );
        key._ease = ease;
        key._euler = euler;
        key._time = SanitizeTime( time );
        key._spin = true;
        addRotationKeyInternal( MOV( key ) );
    }

    void CameraTrack::addLookAtKey( const F32 time, const float3& target, const Angle::DEGREES_F roll, const EaseCurve& ease )
    {
        CameraRotationKey key{};
        key._ease = ease;
        key._euler.roll = roll;
        key._target = target;
        key._time = SanitizeTime( time );
        key._type = CameraRotationKeyType::LOOK_AT_POINT;
        addRotationKeyInternal( MOV( key ) );
    }

    void CameraTrack::addLookAtNodeKey( const F32 time, const I64 nodeGUID, const float3& fallbackTarget, const Angle::DEGREES_F roll, const EaseCurve& ease )
    {
        const auto it = eastl::find( _targetNodes.cbegin(), _targetNodes.cend(), nodeGUID );
        const size_t slot = to_size( it - _targetNodes.cbegin() );
        if ( slot >= U16_MAX )
        {
            return;
        }

        if ( it == _targetNodes.cend() )
        {
            _targetNodes.push_back( nodeGUID );
        }

        CameraRotationKey key{};
        key._ease = ease;
        key._euler.roll = roll;
        key._target = fallbackTarget;
        key._time = SanitizeTime( time );
        key._targetSlot = to_U16( slot );
        key._type = CameraRotationKeyType::LOOK_AT_NODE;
        addRotationKeyInternal( MOV( key ) );
    }

    void CameraTrack::addFoVKey( const F32 time, const Angle::DEGREES_F verticalFoV, const EaseCurve& ease )
    {
        CameraKey<Angle::DEGREES_F> key{ ._ease = ease, ._value = verticalFoV, ._time = SanitizeTime( time ) };
        _duration = std::max( _duration, key._time );
        InsertSorted( _fovKeys, MOV( key ) );
    }

    void CameraTrack::addClipPlanesKey( const F32 time, const float2 zPlanes, const EaseCurve& ease )
    {
        CameraKey<float2> key{ ._ease = ease, ._value = zPlanes, ._time = SanitizeTime( time ) };
        _duration = std::max( _duration, key._time );
        InsertSorted( _clipPlaneKeys, MOV( key ) );
    }

    void CameraTrack::addDepthOfFieldKey( const F32 time, const F32 focalDepth, const F32 aperture, const EaseCurve& ease )
    {
        CameraKey<float2> key{ ._ease = ease, ._value = { focalDepth, aperture }, ._time = SanitizeTime( time ) };
        _duration = std::max( _duration, key._time );
        InsertSorted( _depthOfFieldKeys, MOV( key ) );
    }

    void CameraTrack::addRotationKeyInternal( CameraRotationKey&& key )
    {
        _duration = std::max( _duration, key._time );
        InsertSorted( _rotationKeys, MOV( key ) );
    }

    void CameraTrack::clear() noexcept
    {
        _eyeKeys.clear();
        _rotationKeys.clear();
        _fovKeys.clear();
        _clipPlaneKeys.clear();
        _depthOfFieldKeys.clear();
        _targetNodes.clear();
        _duration = 0.f;
    }

    void CameraTrack::evaluate( const F32 time, const std::span<const float3> nodeTargets, CameraPose& poseInOut ) const noexcept
    {
        if ( !_eyeKeys.empty() )
        {
            poseInOut._eye = EvaluateEye( eyeKeys(), _eyePath, time );
        }

        if ( !_rotationKeys.empty() )
        {
            const RotationContext context
            {
                ._fallbackOrientation = poseInOut._orientation,
                ._nodeTargets = nodeTargets,
                ._fallbackEuler = CameraEuler( poseInOut._orientation ),
                ._eye = poseInOut._eye
            };
            poseInOut._orientation = EvaluateRotation( rotationKeys(), time, context );
        }

        if ( !_fovKeys.empty() )
        {
            poseInOut._fov = CLAMPED( EvaluateFoV( fovKeys(), time ), g_minFoV, g_maxFoV );
        }

        if ( !_clipPlaneKeys.empty() )
        {
            float2 zPlanes = EvaluateLinear( clipPlaneKeys(), time );
            zPlanes.min = std::max( zPlanes.min, Camera::s_minNearZ );
            zPlanes.max = std::max( zPlanes.max, zPlanes.min + g_minClipRange );
            // Cap far so extreme keys (e.g. both FLT_MAX) stay finite for Camera::Perspective
            zPlanes.max = std::min( zPlanes.max, g_maxFarPlane );
            // At large F32 magnitudes g_minClipRange can round away; keep far representably greater than near
            if ( !(zPlanes.max > zPlanes.min) )
            {
                zPlanes.max = std::min( std::nextafter( zPlanes.min, std::numeric_limits<F32>::infinity() ), g_maxFarPlane );
            }
            if ( !(zPlanes.max > zPlanes.min) )
            {
                zPlanes.max = g_maxFarPlane;
                zPlanes.min = std::nextafter( g_maxFarPlane, 0.f );
            }
            poseInOut._zPlanes = zPlanes;
        }

        if ( !_depthOfFieldKeys.empty() )
        {
            const float2 depthOfField = EvaluateLinear( depthOfFieldKeys(), time );
            poseInOut._depthOfField.x = std::max( depthOfField.x, 0.f );
            poseInOut._depthOfField.y = CLAMPED( depthOfField.y, g_FStopValues[0], g_FStopValues[to_base( FStops::COUNT ) - 1u] );
        }
    }

    F32 CameraTrack::duration() const noexcept
    {
        return _duration;
    }

    CameraTrackChannel CameraTrack::channels() const noexcept
    {
        CameraTrackChannel mask = CameraTrackChannel::NONE;
        if ( !_eyeKeys.empty() )
        {
            mask |= CameraTrackChannel::EYE;
        }
        if ( !_rotationKeys.empty() )
        {
            mask |= CameraTrackChannel::ROTATION;
        }
        if ( !_fovKeys.empty() )
        {
            mask |= CameraTrackChannel::FOV;
        }
        if ( !_clipPlaneKeys.empty() )
        {
            mask |= CameraTrackChannel::CLIP_PLANES;
        }
        if ( !_depthOfFieldKeys.empty() )
        {
            mask |= CameraTrackChannel::DEPTH_OF_FIELD;
        }

        return mask;
    }

    bool CameraTrack::empty() const noexcept
    {
        return channels() == CameraTrackChannel::NONE;
    }

    std::span<const CameraKey<float3>> CameraTrack::eyeKeys() const noexcept
    {
        return { _eyeKeys.data(), _eyeKeys.size() };
    }

    std::span<const CameraRotationKey> CameraTrack::rotationKeys() const noexcept
    {
        return { _rotationKeys.data(), _rotationKeys.size() };
    }

    std::span<const CameraKey<Angle::DEGREES_F>> CameraTrack::fovKeys() const noexcept
    {
        return { _fovKeys.data(), _fovKeys.size() };
    }

    std::span<const CameraKey<float2>> CameraTrack::clipPlaneKeys() const noexcept
    {
        return { _clipPlaneKeys.data(), _clipPlaneKeys.size() };
    }

    std::span<const CameraKey<float2>> CameraTrack::depthOfFieldKeys() const noexcept
    {
        return { _depthOfFieldKeys.data(), _depthOfFieldKeys.size() };
    }

    std::span<const I64> CameraTrack::targetNodes() const noexcept
    {
        return { _targetNodes.data(), _targetNodes.size() };
    }

} //namespace Divide
