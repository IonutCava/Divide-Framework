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
#ifndef DVD_SCENE_VIEW_WINDOW_H_
#define DVD_SCENE_VIEW_WINDOW_H_

#include "NodePreviewWindow.h"

struct ImGuiWindow;

namespace Divide {

    enum class SimulationState : U8;

    class SceneViewWindow final : public NodePreviewWindow {
    public:
        static constexpr const char* WINDOW_NAME = "Scene View ###AnimatedTitlePlayState";

        SceneViewWindow(Editor& parent, const Descriptor& descriptor);

        [[nodiscard]] static RenderTargetID GameViewRenderTarget() noexcept;
        void drawInternal() override;

    private:
        enum class Section : U8
        {
            SIMULATION_CENTRE = 0,
            SIMULATION_RIGHT,
            TRANSFORM_CENTRE,
            TRANSFORM_RIGHT,
            COUNT
        };

        void drawSimulationToolbar( SimulationState simulationState );
        void drawTransformToolbar( bool play );
        void drawViewportStateBorder( SimulationState simulationState ) const;
        void drawResetDialog();

        string _stepSecondDetail;
        string _stepSecondTooltip;
        std::array<F32, to_base( Section::COUNT )> _sectionWidths{};
        /// The scene a pending Reset was requested for; a scene change cancels the request
        I64 _resetSceneGUID{ -1 };
        F32 _transformToolbarHeight{ 0.f };
        U32 _stepSecondTicks{ 0u };
        bool _resetConfirmRequested{ false };
    };
} //namespace Divide

#endif //DVD_SCENE_VIEW_WINDOW_H_
