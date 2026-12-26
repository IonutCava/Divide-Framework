/*
   Copyright (c) 2018-2026 DIVIDE-Studio
   Copyright (c) 2009-2026 Ionut Cava

   This file is part of DIVIDE Framework.

   Permission is hereby granted, free of charge, to any person obtaining a copy
   of this software
   and associated documentation files (the "Software"), to deal in the Software
   without restriction,
   including without limitation the rights to use, copy, modify, merge, publish,
   distribute, sublicense,
   and/or sell copies of the Software, and to permit persons to whom the
   Software is furnished to do so,
   subject to the following conditions:

   The above copyright notice and this permission notice shall be included in
   all copies or substantial portions of the Software.

   THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
   IMPLIED,
   INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY, FITNESS FOR A
   PARTICULAR PURPOSE AND NONINFRINGEMENT.
   IN NO EVENT SHALL THE AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM,
   DAMAGES OR OTHER LIABILITY,
   WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM, OUT OF OR
   IN CONNECTION WITH THE SOFTWARE
   OR THE USE OR OTHER DEALINGS IN THE SOFTWARE.

 */

#pragma once
#ifndef DVD_VIEW_ATTACHMENT_H_
#define DVD_VIEW_ATTACHMENT_H_

#include "Core/Math/Headers/TransformInterface.h"
#include "Rendering/Camera/Headers/CameraSnapshot.h"

namespace Divide
{
    /// Attaches a renderable node to one local player's view, for example a first-person weapon. The node's world
    /// transform is then read in view space and the node draws only in that player's own view. See decision 0055.
    struct ViewAttachment
    {
        static constexpr PlayerIndex NO_PLAYER = U8_MAX;

        /// A pose in the view, applied on top of the node's transform. Animate a held object with it rather than with the
        /// transform: it takes effect in the next rendered frame and touches no bounds, shadows or spatial data.
        quatf _poseOrientation{};
        float3 _poseTranslation{ 0.f };
        /// Shrinks the node about the eye. The image stays the same, but the node stays clear of nearby geometry.
        F32 _scale = 0.25f;
        /// The node's own vertical field of view in degrees, or 0 for the view's
        F32 _verticalFoV = 0.f;
        PlayerIndex _player = NO_PLAYER;

        [[nodiscard]] bool attached() const noexcept { return _player != NO_PLAYER; }

        bool operator==( const ViewAttachment& ) const = default;
    };

    /// Whether a node draws in a pass. `viewPlayer` is the player whose own camera renders it, or ViewAttachment::NO_PLAYER for
    /// everything else, such as shadows, reflections and probes. `eyePlayer` is that player too, and also the one from whose eye
    /// a refraction looks. A node hidden from a player is missing wherever that player's eye looks from.
    [[nodiscard]] constexpr bool DrawsInView( const PlayerIndex attachedTo,
                                              const PlayerIndex hiddenFrom,
                                              const PlayerIndex viewPlayer,
                                              const PlayerIndex eyePlayer ) noexcept
    {
        const bool attachedElsewhere = attachedTo != ViewAttachment::NO_PLAYER && attachedTo != viewPlayer;
        return !attachedElsewhere && ( eyePlayer == ViewAttachment::NO_PLAYER || hiddenFrom != eyePlayer );
    }

    /// Places a view-space transform in the world in front of the camera: posed first, then scaled about the eye
    [[nodiscard]] inline TransformValues PlaceInView( const TransformValues& viewSpace, const CameraSnapshot& camera, const ViewAttachment& attachment ) noexcept
    {
        TransformValues ret{};
        // The camera's orientation rotates from the world into the view
        const quatf viewToWorld = camera._orientation.inverse();
        ret._translation = camera._eye + viewToWorld * ( ( attachment._poseOrientation * viewSpace._translation + attachment._poseTranslation ) * attachment._scale );
        ret._orientation = viewToWorld * attachment._poseOrientation * viewSpace._orientation;
        ret._scale = viewSpace._scale * attachment._scale;
        return ret;
    }

    /// How much larger the node's own field of view makes it on screen. Taken from the camera that draws it, because a view can
    /// change shape between the scene update and the frame.
    [[nodiscard]] inline F32 ProjectionScale( const CameraSnapshot& camera, const ViewAttachment& attachment ) noexcept
    {
        const auto halfTangent = []( const Angle::DEGREES_F fov ) { return std::tan( Angle::to_RADIANS( fov ).value * 0.5f ); };
        return attachment._verticalFoV > 0.f ? halfTangent( camera._fov ) / halfTangent( Angle::DEGREES_F{ attachment._verticalFoV } ) : 1.f;
    }
} // namespace Divide

#endif // DVD_VIEW_ATTACHMENT_H_
