/*
Copyright (c) 2018 DIVIDE-Studio
Copyright (c) 2009 Ionut Cava

This file is part of DIVIDE Framework.

Permission is hereby granted, free of charge, to any person obtaining a copy of
this software
and associated documentation files (the "Software"), to deal in the Software
without restriction,
including without limitation the rights to use, copy, modify, merge, publish,
distribute, sublicense,
and/or sell copies of the Software, and to permit persons to whom the Software
is furnished to do so,
subject to the following conditions:

The above copyright notice and this permission notice shall be included in all
copies or substantial portions of the Software.

THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
IMPLIED,
INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY, FITNESS FOR A
PARTICULAR PURPOSE AND NONINFRINGEMENT.
IN NO EVENT SHALL THE AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM,
DAMAGES OR OTHER LIABILITY,
WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM, OUT OF OR IN
CONNECTION WITH THE SOFTWARE
OR THE USE OR OTHER DEALINGS IN THE SOFTWARE.

*/

#pragma once
#ifndef DVD_SELECTION_COMPONENT_H_
#define DVD_SELECTION_COMPONENT_H_

#include "SGNComponent.h"

namespace Divide {
BEGIN_COMPONENT(Selection, ComponentType::SELECTION)
    public:
       enum class SelectionType : U8
       {
           NONE = 0,
           HOVERED,
           PARENT_HOVERED,
           SELECTED,
           PARENT_SELECTED,
           COUNT
       };
    public:
        SelectionComponent(SceneGraphNode* parentSGN, PlatformContext& context);
        ~SelectionComponent() override;

        /// Outline channel picked by the game, such as a team. Child nodes without a channel of their own inherit it.
        /// Hovering or selecting the node takes precedence. See Config::Stencil.
        void highlightChannel(U8 channel) noexcept;
        [[nodiscard]] U8 highlightChannel() const noexcept { return _highlightChannel; }

        /// The channel to outline a node with: selection, then hover, then the nearest game channel up the hierarchy.
        [[nodiscard]] static U8 ActiveHighlightChannel(const SceneGraphNode& node);
        [[nodiscard]] static constexpr U8 PickHighlightChannel(const bool selected, const bool hovered, const U8 gameChannel) noexcept
        {
            return selected ? Config::Stencil::SELECTION_HIGHLIGHT_CHANNEL
                 : hovered  ? Config::Stencil::HOVER_HIGHLIGHT_CHANNEL
                            : gameChannel;
        }

        PROPERTY_R_IW( SelectionType, selectionType, SelectionType::NONE);

        PROPERTY_R_IW( bool, hoverHighlightEnabled, true);
        PROPERTY_R_IW( bool, selectionHighlightEnabled, true);
        PROPERTY_R_IW( bool, selectionWidgetEnabled, true);

    private:
        U8 _highlightChannel = Config::Stencil::NO_HIGHLIGHT_CHANNEL;

        /// Components with a game channel. While it is zero, no node needs to search its ancestors.
        static std::atomic<U32> s_highlightChannelUsers;

END_COMPONENT(Selection);

} //namespace Divide

#endif //DVD_SELECTION_COMPONENT_H_
