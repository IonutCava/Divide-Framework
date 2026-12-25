// Copyright (c) 2026 DIVIDE-Studio

#include "Headers/EditorCameraControl.h"

#include "Rendering/Camera/Headers/Camera.h"

namespace Divide
{
    namespace
    {
        using namespace Config::EditorCamera;

        enum class HeldKey : U16
        {
            FORWARD     = toBit( 1 ),
            BACKWARD    = toBit( 2 ),
            LEFT        = toBit( 3 ),
            RIGHT       = toBit( 4 ),
            UP          = toBit( 5 ),
            DOWN        = toBit( 6 ),
            LEFT_SHIFT  = toBit( 7 ),
            RIGHT_SHIFT = toBit( 8 ),
            LEFT_ALT    = toBit( 9 ),
            RIGHT_ALT   = toBit( 10 )
        };

        constexpr U16 SHIFT_KEYS = to_base( HeldKey::LEFT_SHIFT ) | to_base( HeldKey::RIGHT_SHIFT );
        constexpr U16 ALT_KEYS   = to_base( HeldKey::LEFT_ALT ) | to_base( HeldKey::RIGHT_ALT );

        [[nodiscard]] U16 ToHeldKey( const Input::KeyCode key ) noexcept
        {
            switch ( key )
            {
                case Input::KeyCode::KC_W:      return to_base( HeldKey::FORWARD );
                case Input::KeyCode::KC_S:      return to_base( HeldKey::BACKWARD );
                case Input::KeyCode::KC_A:      return to_base( HeldKey::LEFT );
                case Input::KeyCode::KC_D:      return to_base( HeldKey::RIGHT );
                case Input::KeyCode::KC_E:      return to_base( HeldKey::UP );
                case Input::KeyCode::KC_Q:      return to_base( HeldKey::DOWN );
                case Input::KeyCode::KC_LSHIFT: return to_base( HeldKey::LEFT_SHIFT );
                case Input::KeyCode::KC_RSHIFT: return to_base( HeldKey::RIGHT_SHIFT );
                case Input::KeyCode::KC_LMENU:  return to_base( HeldKey::LEFT_ALT );
                case Input::KeyCode::KC_RMENU:  return to_base( HeldKey::RIGHT_ALT );
                default:                        return 0u;
            }
        }

        /// Heading 0 looks along -Z and grows to the right. A positive pitch looks up.
        [[nodiscard]] float3 DirectionFromAngles( const F32 heading, const F32 pitch ) noexcept
        {
            return { std::sin( heading ) * std::cos( pitch ), std::sin( pitch ), -std::cos( heading ) * std::cos( pitch ) };
        }

        [[nodiscard]] float3 Turned( const float3& forward, const I32 xPixels, const I32 yPixels ) noexcept
        {
            const F32 radiansPerPixel = Angle::to_RADIANS( Angle::DEGREES_F{ DEGREES_PER_PIXEL } );
            const F32 maxPitch        = Angle::to_RADIANS( Angle::DEGREES_F{ MAX_PITCH_DEGREES } );

            const F32 heading = std::atan2( forward.x, -forward.z ) + to_F32( xPixels ) * radiansPerPixel;
            const F32 pitch   = std::asin( CLAMPED( forward.y, -1.f, 1.f ) ) - to_F32( yPixels ) * radiansPerPixel;
            return DirectionFromAngles( heading, CLAMPED( pitch, -maxPitch, maxPitch ) );
        }

        /// Kept away from straight up and down, where only the up direction still tells the heading
        [[nodiscard]] float3 ForwardOf( const Camera& camera ) noexcept
        {
            const F32    maxPitch = Angle::to_RADIANS( Angle::DEGREES_F{ MAX_PITCH_DEGREES } );
            const float3 forward  = camera.viewMatrix().getForwardDirection();
            if ( std::abs( forward.y ) < std::sin( maxPitch ) )
            {
                return forward;
            }
            const float3 heading = camera.viewMatrix().getUpDirection() * -std::copysign( 1.f, forward.y );
            return DirectionFromAngles( std::atan2( heading.x, -heading.z ), std::copysign( maxPitch, forward.y ) );
        }

        /// The far target keeps the direction exact when the eye is kilometres away from the origin
        void Place( Camera& camera, const float3& eye, const float3& forward )
        {
            constexpr F32 TARGET_DISTANCE = 1000.f;
            camera.lookAt( eye, eye + forward * TARGET_DISTANCE, WORLD_Y_AXIS );
        }

        [[nodiscard]] F32 HalfVerticalFoV( const Camera& camera ) noexcept
        {
            return Angle::to_RADIANS( camera.snapshot()._fov ) * 0.5f;
        }
    }

    bool EditorCameraControl::IsFlyKey( const Input::KeyCode key ) noexcept
    {
        return ( ToHeldKey( key ) & ~( SHIFT_KEYS | ALT_KEYS ) ) != 0u;
    }

    void EditorCameraControl::onKey( const Input::KeyCode key, const bool pressed ) noexcept
    {
        const U16 heldKey = ToHeldKey( key );
        _heldKeys = to_U16( pressed ? _heldKeys | heldKey : _heldKeys & ~heldKey );
    }

    void EditorCameraControl::onMouseMoved( const I32 xPixels, const I32 yPixels ) noexcept
    {
        _xPixels += xPixels;
        _yPixels += yPixels;
    }

    void EditorCameraControl::onWheel( Camera& camera, const I32 ticks )
    {
        if ( drag() == Drag::LOOK )
        {
            adjustSpeed( camera, ticks );
            return;
        }

        const F32 distance = std::max( _pivotDistance * std::pow( ZOOM_FACTOR, to_F32( -ticks ) ), MIN_PIVOT_DISTANCE );
        // At the closest distance the point ahead moves along, so the camera never gets stuck
        const F32 step = COMPARE( distance, _pivotDistance ) ? to_F32( ticks ) * MIN_PIVOT_DISTANCE * ( ZOOM_FACTOR - 1.f )
                                                             : _pivotDistance - distance;
        camera.setEye( camera.snapshot()._eye + camera.viewMatrix().getForwardDirection() * step );
        _pivotDistance = distance;
    }

    void EditorCameraControl::adjustSpeed( Camera& camera, const I32 steps ) noexcept
    {
        F32& speed = camera.speedFactor().move;
        speed = CLAMPED( speed * std::pow( SPEED_FACTOR, to_F32( steps ) ), MIN_SPEED, MAX_SPEED );
        _speedShownSeconds = SPEED_SHOWN_SECONDS;
    }

    void EditorCameraControl::update( Camera& camera, const F32 deltaSeconds, const F32 viewHeightPixels )
    {
        _speedShownSeconds = std::max( _speedShownSeconds - deltaSeconds, 0.f );

        const I32 xPixels = std::exchange( _xPixels, 0 );
        const I32 yPixels = std::exchange( _yPixels, 0 );

        float3 eye     = camera.snapshot()._eye;
        float3 forward = ForwardOf( camera );
        bool   changed = false;

        if ( xPixels != 0 || yPixels != 0 )
        {
            switch ( drag() )
            {
                case Drag::LOOK:
                {
                    forward = Turned( forward, xPixels, yPixels );
                    changed = true;
                } break;
                case Drag::ORBIT:
                {
                    const float3 pivot = eye + forward * _pivotDistance;
                    forward = Turned( forward, xPixels, yPixels );
                    eye     = pivot - forward * _pivotDistance;
                    changed = true;
                } break;
                case Drag::PAN:
                {
                    if ( viewHeightPixels > 0.f )
                    {
                        const F32 metresPerPixel = 2.f * _pivotDistance * std::tan( HalfVerticalFoV( camera ) ) / viewHeightPixels;
                        eye -= camera.viewMatrix().getRightDirection() * ( to_F32( xPixels ) * metresPerPixel );
                        eye += camera.viewMatrix().getUpDirection() * ( to_F32( yPixels ) * metresPerPixel );
                        changed = true;
                    }
                } break;
                default: break;
            }
        }

        float3 direction = VECTOR3_ZERO;
        if ( drag() == Drag::LOOK )
        {
            const auto axis = [this]( const HeldKey positive, const HeldKey negative )
            {
                return ( ( _heldKeys & to_base( positive ) ) != 0u ? 1.f : 0.f ) - ( ( _heldKeys & to_base( negative ) ) != 0u ? 1.f : 0.f );
            };

            const float3 right = Normalized( Cross( forward, WORLD_Y_AXIS ) );
            direction += forward * axis( HeldKey::FORWARD, HeldKey::BACKWARD );
            direction += right * axis( HeldKey::RIGHT, HeldKey::LEFT );
            direction += WORLD_Y_AXIS * axis( HeldKey::UP, HeldKey::DOWN );
        }

        float3 targetVelocity = VECTOR3_ZERO;
        if ( direction.lengthSquared() > EPSILON_F32 )
        {
            const F32 boost = ( _heldKeys & SHIFT_KEYS ) != 0u ? FAST_FACTOR : 1.f;
            targetVelocity = Normalized( direction ) * ( camera.speedFactor().move * boost );
        }

        _velocity += ( targetVelocity - _velocity ) * ( 1.f - std::exp( -deltaSeconds / SMOOTHING_SECONDS ) );
        if ( _velocity.lengthSquared() > SQUARED( MIN_SPEED * 0.01f ) )
        {
            eye += _velocity * deltaSeconds;
            changed = true;
        }
        else
        {
            _velocity = VECTOR3_ZERO;
        }

        if ( changed )
        {
            Place( camera, eye, forward );
        }
    }

    void EditorCameraControl::frame( Camera& camera, const BoundingSphere& bounds )
    {
        frame( camera, bounds, ForwardOf( camera ) );
    }

    void EditorCameraControl::frameFromHome( Camera& camera, const BoundingSphere& bounds )
    {
        frame( camera, bounds, DirectionFromAngles( Angle::to_RADIANS( Angle::DEGREES_F{ HOME_HEADING_DEGREES } ), Angle::to_RADIANS( Angle::DEGREES_F{ HOME_PITCH_DEGREES } ) ) );
    }

    void EditorCameraControl::frame( Camera& camera, const BoundingSphere& bounds, const float3& forward )
    {
        const F32 radius = bounds._sphere.radius > MIN_FRAMED_RADIUS ? bounds._sphere.radius : DEFAULT_FRAMED_RADIUS;
        const F32 halfVerticalFoV = HalfVerticalFoV( camera );
        const F32 halfHorizontalFoV = std::atan( std::tan( halfVerticalFoV ) * camera.snapshot()._aspectRatio );

        _velocity      = VECTOR3_ZERO;
        _pivotDistance = std::max( radius / std::sin( std::min( halfVerticalFoV, halfHorizontalFoV ) ),
                                   radius + camera.snapshot()._zPlanes.min * 2.f );
        const float2 zPlanes = camera.snapshot()._zPlanes;
        if ( const F32 farEdge = _pivotDistance + radius; farEdge > zPlanes.max )
        {
            camera.setProjection( float2{ zPlanes.min, farEdge } );
        }
        Place( camera, bounds._sphere.center - forward * _pivotDistance, forward );
    }

    bool EditorCameraControl::altHeld() const noexcept
    {
        return ( _heldKeys & ALT_KEYS ) != 0u;
    }

    bool EditorCameraControl::showSpeed() const noexcept
    {
        return _speedShownSeconds > 0.f;
    }

    BoundingSphere OverviewBounds( const std::span<const BoundingBox> objects )
    {
        if ( objects.empty() )
        {
            return {};
        }

        vector<F32> values( objects.size() );
        const auto middleOf = [&values, objects]( const auto& valueOf )
        {
            std::transform( std::begin( objects ), std::end( objects ), std::begin( values ), valueOf );
            const auto middle = std::begin( values ) + ( values.size() - 1u ) / 2u;
            std::nth_element( std::begin( values ), middle, std::end( values ) );
            return *middle;
        };

        const float3 centre{ middleOf( []( const BoundingBox& object ) { return object.getCenter().x; } ),
                             middleOf( []( const BoundingBox& object ) { return object.getCenter().y; } ),
                             middleOf( []( const BoundingBox& object ) { return object.getCenter().z; } ) };
        const auto reach = [&centre]( const BoundingBox& object )
        {
            return object.getCenter().distance( centre ) + object.getHalfExtent().length();
        };
        const F32 middleReach = middleOf( reach );
        const F32 maxReach = std::max( middleReach, CLAMPED( middleReach * OVERVIEW_REACH_FACTOR, MIN_OVERVIEW_REACH, MAX_OVERVIEW_RADIUS ) );

        BoundingBox bounds{};
        bounds.reset();
        for ( const BoundingBox& object : objects )
        {
            if ( reach( object ) <= maxReach )
            {
                bounds.add( object );
            }
        }

        BoundingSphere overview{};
        overview.fromBoundingBox( bounds );
        overview._sphere.radius = std::min( overview._sphere.radius, MAX_OVERVIEW_RADIUS );
        return overview;
    }
} //namespace Divide
