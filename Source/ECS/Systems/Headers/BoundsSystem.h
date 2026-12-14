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
#ifndef DVD_BOUNDS_SYSTEM_H_
#define DVD_BOUNDS_SYSTEM_H_

#include "ECSSystem.h"

#include "Core/Headers/PlatformContextComponent.h"
#include "ECS/Components/Headers/BoundsComponent.h"

namespace Divide {

class SceneGraph;
namespace Attorney
{
    class BoundsSystemSceneGraph;
}

class BoundsSystem final : public PlatformContextComponent,
                           public ECSSystem<BoundsSystem, BoundsComponent> {
    using Parent = ECSSystem<BoundsSystem, BoundsComponent>;
public:
    BoundsSystem(ECS::ECSEngine& parentEngine, PlatformContext& context);
    virtual ~BoundsSystem() override;

    void PreUpdate(F32 dt) override;
    void Update(F32 dt) override;
    void PostUpdate(F32 dt) override;
    /// Recomputes every flagged bounding volume now, outside the scene update. Main thread only.
    void resolveDirtyBounds();

private:
    void flagChangedBounds();
    /// Captures changed source bounds as reference boxes, then lets parents aggregate their children's boxes
    void refreshReferenceBounds();
    void updateDirtyBounds(bool collectDebugDraw);

    friend class Attorney::BoundsSystemSceneGraph;
    void (*_beforeBoundsUpdate)(void*) = nullptr;
    void* _beforeBoundsContext = nullptr;

    // Components touched this frame, reused across frames so steady-state updates never allocate.
    vector<BoundsComponent*> _refChangedComponents;
    vector<BoundsComponent*> _dirtyComponents;
    vector<BoundsComponent*> _debugDrawComponents;
    bool _renderAABB{false};
    bool _renderOBB{false};
    bool _renderBS{false};
};

namespace Attorney
{
    class BoundsSystemSceneGraph
    {
        friend class Divide::SceneGraph;

        static void beforeBoundsUpdate(BoundsSystem& system, void (*callback)(void*), void* context) noexcept
        {
            system._beforeBoundsUpdate = callback;
            system._beforeBoundsContext = context;
        }
    };
}
}

#endif //DVD_BOUNDS_SYSTEM_H_
