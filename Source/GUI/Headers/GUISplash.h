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

class GUISplash
{
   public:
    GUISplash(std::string_view splashImageName, vec2<U16> dimensions);
    ~GUISplash();

    void render( GFXDevice& context,
                 const vec2<U16>& drawableSize,
                 bool fullscreen,
                 const FColour4& backgroundColour );

   private:
    vec2<U16> _dimensions;
    Handle<Texture> _splashImage = INVALID_HANDLE<Texture>;
    Handle<ShaderProgram> _splashShader = INVALID_HANDLE<ShaderProgram>;
    UniformData _uniformData{};
};

};  // namespace Divide

#endif //DVD_GUI_SPLASH_H
