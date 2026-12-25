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
#ifndef DVD_RIGID_BODY_SYSTEM_H_
#define DVD_RIGID_BODY_SYSTEM_H_

#include "ECSSystem.h"
#include "Core/Headers/PlatformContextComponent.h"
#include "ECS/Components/Headers/RigidBodyComponent.h"

namespace Divide {
    class RigidBodySystem final : public PlatformContextComponent,
                                  public ECSSystem<RigidBodySystem, RigidBodyComponent>
    {
        using Parent = ECSSystem<RigidBodySystem, RigidBodyComponent>;

    public:
        RigidBodySystem(ECS::ECSEngine& parentEngine, PlatformContext& context);

        void OnFrameStart() override;
        /// Per-tick pose sync for existing bodies; create, group, shape and world membership stay on OnFrameStart
        void syncExistingBodies(U64 simulatedStepUS);
        [[nodiscard]] bool hasComponents() const noexcept { return !_componentCache.empty(); }
        [[nodiscard]] bool showsCollider() const noexcept { return _showsCollider; }

        /// While the owning scene is inactive (retained after a switch) its bodies leave the world and are not synced
        void sceneActive(bool state);

        void onSimulationReset();

    private:
        bool _sceneActive = true;
        bool _showsCollider = false; ///< At least one component has its collider shown
    };
}

#endif //DVD_RIGID_BODY_SYSTEM_H_
