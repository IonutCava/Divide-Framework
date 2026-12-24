/* Copyright (c) 2018 DIVIDE-Studio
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
#ifndef DVD_ECS_MANAGER_H_
#define DVD_ECS_MANAGER_H_

#include "ECS/Engine.h"
#include "Core/Headers/PlatformContextComponent.h"

namespace Divide {
    class ByteBuffer;
    class SceneGraphNode;
    namespace XML
    {
        struct WrittenNode;
    }

    class ECSManager final : public PlatformContextComponent {
        public:
            ECSManager(PlatformContext& context, ECS::ECSEngine& engine);

            /// The write of the last collected node files ended. See XML::SaveSnapshot::_writtenNodes. Every other node keeps its
            /// edits in the saved scene state
            void onSceneFileWriteEnd(std::span<const XML::WrittenNode> writtenNodes);

            [[nodiscard]] bool saveCache(const SceneGraphNode* sgn, ByteBuffer& outputBuffer) const;
            [[nodiscard]] bool loadCache(SceneGraphNode* sgn, ByteBuffer& inputBuffer) const;

            void invalidateComponentCaches();

            /// Called when the owning scene becomes active or is switched away from while being retained
            void sceneActive(bool state);

            /// The scene's simulation starts: systems record the runtime state a reset returns to (the animation selection)
            void onSimulationBegin();
            /// Restores the animation selection recorded at onSimulationBegin(), moves rigid bodies and character controllers
            /// to their nodes' restored transforms and clears their motion state (velocities, ground state)
            void onSimulationReset();
            /// Resolves pending transforms and bounds immediately and snaps interpolation history. Main thread, outside the scene update.
            void resolveTransformsNow();

            REFERENCE_R(ECS::ECSEngine, ecsEngine);
    };

    FWD_DECLARE_MANAGED_CLASS(ECSManager);

} //namespace Divide

#endif //DVD_ECS_MANAGER_H_
