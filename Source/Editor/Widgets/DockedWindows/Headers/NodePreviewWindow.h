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
#ifndef DVD_EDITOR_NODE_PREVIEW_WINDOW_H_
#define DVD_EDITOR_NODE_PREVIEW_WINDOW_H_

#include "Editor/Widgets/Headers/DockedWindow.h"

namespace Divide
{
    class Camera;
    class Texture;
    class NodePreviewWindow : public DockedWindow
    {
        public:
        NodePreviewWindow( Editor& parent, const Descriptor& descriptor );

        void drawInternal() override;
        static void UpdateCamera( Camera& camera, const float3& centre, F32 radius, bool frameSubject );
        /// Keeps the subject the same size relative to the narrower side of the view
        static void ResizeCamera( Camera& camera, F32 aspectRatio );
        static void OrbitCamera( Camera& camera, F32 xRel, F32 yRel ) noexcept;
        static void ZoomCamera( Camera& camera, I32 ticks ) noexcept;
        /// Ignores the alpha of the image
        static void DrawImage( ImDrawList& drawList, Handle<Texture> image, ImVec2 min, ImVec2 max );

        [[nodiscard]] const Rect<I32>& sceneRect( bool globalCoords ) const noexcept;
        PROPERTY_R( vec2<U16>, previewSize, {} );

        protected:
        void drawInternal( Handle<Texture> tex, F32 bottomReserve = 30.f );
        void updateBounds( Rect<I32> imageRect );

        bool button( bool enabled, const char* label, const char* tooltip, bool small = false );

        protected:
        Rect<I32> _sceneRect[2];
        ImVec2 _imageMin{};
        ImVec2 _imageMax{};
        string    _originalName;
    };
} //namespace Divide

#endif //DVD_EDITOR_NODE_PREVIEW_WINDOW_H_
