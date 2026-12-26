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
        void onMouseMoved( I32 xPixels, I32 yPixels ) noexcept;
        /// Changes the speed during a look drag and moves the camera towards or away from what it looks at otherwise
        void onWheel( Camera& camera, I32 ticks );
        void adjustSpeed( Camera& camera, I32 steps ) noexcept;

        void update( Camera& camera, F32 deltaSeconds, F32 viewHeightPixels );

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

        std::array<int2, to_base( Drag::COUNT )> _movedPixels{}; ///< Since the last update, by the drag it belongs to
        float3 _velocity{ VECTOR3_ZERO };
        F32 _speedShownSeconds{ 0.f };
        U16 _heldKeys{ 0u };
    };

    /// Sphere around the objects to show when a scene opens
    [[nodiscard]] BoundingSphere OverviewBounds( std::span<const BoundingBox> objects );
} //namespace Divide

#endif //DVD_EDITOR_CAMERA_CONTROL_H_
