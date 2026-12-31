/*
   Copyright (c) 2026 DIVIDE-Studio
   Copyright (c) 2009-2026 Ionut Cava

   This file is part of DIVIDE Framework.
   SPDX-License-Identifier: MIT
*/

#pragma once
#ifndef DVD_EDITOR_CAMERA_CONTROL_H_
#define DVD_EDITOR_CAMERA_CONTROL_H_

#include "Core/Math/BoundingVolumes/Headers/BoundingBox.h"
#include "Core/Math/BoundingVolumes/Headers/BoundingSphere.h"
#include "Platform/Input/Headers/Input.h"

namespace Divide
{
    class Camera;
    struct CameraSnapshot;

    /// Moves the editor's own camera from mouse and keyboard input
    class EditorCameraControl
    {
      public:
        enum class Drag : U8
        {
            NONE = 0,
            LOOK, ///< Turns the camera and lets the fly keys move it
            ORBIT,
            PAN,
            COUNT
        };

        [[nodiscard]] static bool IsFlyKey( Input::KeyCode key ) noexcept;

        /// Needs every key event, or a released key counts as held
        void onKey( Input::KeyCode key, bool pressed ) noexcept;
        /// Moves the camera at once, so a drag, a key press and the wheel act in the order they came
        void onMouseMoved( Camera& camera, I32 xPixels, I32 yPixels, F32 viewHeightPixels );
        /// Changes the speed during a look drag and moves the camera towards or away from what it looks at otherwise
        void onWheel( Camera& camera, I32 ticks );
        void adjustSpeed( Camera& camera, I32 steps ) noexcept;

        void update( Camera& camera, F32 deltaSeconds );

        /// Moves the camera so that it shows the whole sphere, without turning it. Moves the far plane out if it would cut the sphere.
        void frame( Camera& camera, const BoundingSphere& bounds );
        /// The same, from the direction a scene opens with
        void frameFromHome( Camera& camera, const BoundingSphere& bounds );

        [[nodiscard]] bool altHeld() const noexcept;
        /// True for a short time after the speed changed
        [[nodiscard]] bool showSpeed() const noexcept;

        PROPERTY_RW( Drag, drag, Drag::NONE );
        PROPERTY_R( F32, pivotDistance, 10.f ); ///< To the point the camera orbits, in metres

      private:
        void frame( Camera& camera, const BoundingSphere& bounds, const float3& forward );

        float3 _velocity{ VECTOR3_ZERO };
        F32 _speedShownSeconds{ 0.f };
        U16 _heldKeys{ 0u };
    };

    /// Sphere around the objects to show when a scene opens
    [[nodiscard]] BoundingSphere OverviewBounds( std::span<const BoundingBox> objects );

    enum class CameraLensField : U8
    {
        ASPECT_RATIO = 0,
        VERTICAL_FOV, ///< In degrees
        NEAR_PLANE,
        FAR_PLANE,
        COUNT
    };

    /// Lowest and highest value that gives this camera a usable projection
    [[nodiscard]] float2 CameraLensLimits( CameraLensField field, const CameraSnapshot& snapshot ) noexcept;
    [[nodiscard]] F32 CameraLens( const Camera& camera, CameraLensField field ) noexcept;
    /// Clamps the value to the limits
    void SetCameraLens( Camera& camera, CameraLensField field, F32 value );
    /// For undo: the value may be outside the limits, but is clamped if the other clip plane has moved past it
    void RestoreCameraLens( Camera& camera, CameraLensField field, F32 value );
    /// Ignores a rectangle without a width or height
    void SetCameraOrthoRect( Camera& camera, const float4& rect );
} //namespace Divide

#endif //DVD_EDITOR_CAMERA_CONTROL_H_
