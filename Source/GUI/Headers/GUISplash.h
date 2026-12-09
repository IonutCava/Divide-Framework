/*
   Copyright (c) 2018 DIVIDE-Studio
   Copyright (c) 2009 Ionut Cava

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
#ifndef DVD_GUI_SPLASH_H
#define DVD_GUI_SPLASH_H

#include "Platform/Video/Headers/PushConstants.h"

namespace Divide
{

class Texture;
class ShaderProgram;

class GFXDevice;
class ResourceCache;

/// Compute the aspect-preserving, centered viewport the splash image fills within
/// `drawable` (in drawable pixels). The surrounding letterbox/pillarbox area is left
/// clear. Exposed as a free function so the geometry is unit-testable.
[[nodiscard]] Rect<I32> ComputeSplashViewport( const vec2<U16>& image, const vec2<U16>& drawable );

/// Brightness multiplier for the splash at `elapsedAppTimeUS` of application time. It follows a raised cosine of the given
/// period: 1 at time zero, `1 - amplitude` at half a period, back to 1 after a full period. `amplitude` is clamped to [0, 1].
/// A zero period or amplitude returns 1. When the screen does not encode to sRGB the shader multiplies sRGB-encoded values, so the
/// multiplier is raised to 1/2.2 to give the same perceived depth as the linear multiply on an sRGB screen.
/// Exposed as a free function so the curve is unit-testable.
[[nodiscard]] F32 SplashPulseMultiplier( U64 elapsedAppTimeUS, U32 periodMS, F32 amplitude, bool screenIsSRGB ) noexcept;

class GUISplash
{
   public:
    GUISplash(std::string_view splashImageName, vec2<U16> dimensions);
    ~GUISplash();

    /// Called once for every frame the splash is presented, including every frame while a scene loads.
    /// `elapsedAppTimeUS` is application time since the splash started (never game time, which is frozen
    /// during warmup). It drives the brightness pulse (`SplashPulseMultiplier`) through the shader's `multiplier` uniform.
    void render( GFXDevice& context,
                 const vec2<U16>& drawableSize,
                 bool fullscreen,
                 const FColour4& backgroundColour,
                 U64 elapsedAppTimeUS );

    [[nodiscard]] U64 elapsedAppTimeUS() const noexcept { return _elapsedAppTimeUS; }

   private:
    U64 _elapsedAppTimeUS = 0u;
    vec2<U16> _dimensions;
    Handle<Texture> _splashImage = INVALID_HANDLE<Texture>;
    Handle<ShaderProgram> _splashShader = INVALID_HANDLE<ShaderProgram>;
    UniformData _uniformData{};
};

};  // namespace Divide

#endif //DVD_GUI_SPLASH_H
