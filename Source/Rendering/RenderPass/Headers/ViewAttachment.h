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

        /// Shrinks the node about the eye. The image stays the same, but the node stays clear of nearby geometry.
        F32 _scale = 0.25f;
        /// Multiplies the node's size on screen: tan( view FoV / 2 ) / tan( node FoV / 2 )
        F32 _projectionScale = 1.f;
        PlayerIndex _player = NO_PLAYER;

        [[nodiscard]] bool attached() const noexcept { return _player != NO_PLAYER; }

        bool operator==( const ViewAttachment& ) const = default;
    };

    /// Places a view-space transform in the world in front of the camera, scaled about the eye
    [[nodiscard]] inline TransformValues PlaceInView( const TransformValues& viewSpace, const CameraSnapshot& camera, const F32 scale ) noexcept
    {
        TransformValues ret{};
        // The camera's orientation rotates from the world into the view
        const quatf viewToWorld = camera._orientation.inverse();
        ret._translation = camera._eye + viewToWorld * ( viewSpace._translation * scale );
        ret._orientation = viewToWorld * viewSpace._orientation;
        ret._scale = viewSpace._scale * scale;
        return ret;
    }
} // namespace Divide

#endif // DVD_VIEW_ATTACHMENT_H_
