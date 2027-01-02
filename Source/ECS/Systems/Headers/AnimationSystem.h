/*
Copyright (c) 2018-2026 DIVIDE-Studio
Copyright (c) 2009-2026 Ionut Cava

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
#ifndef DVD_ANIMATION_SYSTEM_H_
#define DVD_ANIMATION_SYSTEM_H_

#include "ECSSystem.h"
#include "Core/Headers/PlatformContextComponent.h"
#include "ECS/Components/Headers/AnimationComponent.h"

namespace Divide {
    class AnimationSystem final : public PlatformContextComponent,
                                  public ECSSystem<AnimationSystem, AnimationComponent> {
        using Parent = ECSSystem<AnimationSystem, AnimationComponent>;
        friend class Attorney::AnimationSystemTestAccess;
      public:
        AnimationSystem(ECS::ECSEngine& parentEngine, PlatformContext& context);

        void PreUpdate(F32 dt) override;
        void Update(F32 dt) override;
        void PostUpdate(F32 dt) override;

        /// Adds the pose of every character to this frame's table. Call it on the main thread, before anything is prepared for drawing.
        void requestSkinPalettes( Animation::SkinPaletteTable& tableInOut );
        /// Tells every character where the GPU finds the palettes of this frame and of the previous one.
        /// See AnimationComponent::placeSkinPalettes.
        void placeSkinPalettes( U32 currentBase, U32 previousBase );

        /// Every animation component. Valid until one is added or removed.
        [[nodiscard]] std::span<AnimationComponent* const> components();

        bool saveCache(const SceneGraphNode* sgn, ByteBuffer& outputBuffer) override;
        bool loadCache(SceneGraphNode* sgn, ByteBuffer& inputBuffer) override;

        void onSimulationBegin() noexcept;
        void onSimulationReset();
        [[nodiscard]] bool simulating() const noexcept { return _simulating; }

        void toggleAnimationState(bool state) noexcept;
        [[nodiscard]] bool getAnimationState() const noexcept;

      private:
        /// Moves the fades and layers of every blending character
        void advanceBlendedPoses(F32 dt);

        U64 _tick = 0u; ///< Of the last Update
        bool _simulating = false;
    };
}

#endif //DVD_ANIMATION_SYSTEM_H_
