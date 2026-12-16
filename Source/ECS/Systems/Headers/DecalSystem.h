/*
   Copyright (c) 2026 DIVIDE-Studio
   This file is part of DIVIDE Framework.
   SPDX-License-Identifier: MIT
*/

#pragma once
#ifndef DVD_DECAL_SYSTEM_H_
#define DVD_DECAL_SYSTEM_H_

#include "ECSSystem.h"
#include "ECS/Components/Headers/DecalComponent.h"
#include "Rendering/Decals/Headers/DecalStore.h"

namespace Divide
{
    class DecalPool;

    /// Moves authored decal components into the scene's DecalPool. Components only flag changes, because transform events
    /// arrive on worker threads; this system writes the store from one thread at a defined point of the fixed step.
    class DecalSystem final : public ECSSystem<DecalSystem, DecalComponent>
    {
        using Parent = ECSSystem<DecalSystem, DecalComponent>;

    public:
        explicit DecalSystem(ECS::ECSEngine& parentEngine);
        ~DecalSystem() override;

        /// Registers new and re-enabled components, updates changed ones and releases the slots of disabled and destroyed
        /// ones. Run it after the step's scene update and event queue. New components register in scene-graph path order,
        /// so overlapping decals of equal priority stack the same way on every run, whatever order the loader created them in.
        void syncToPool(DecalPool& pool);

        /// Unique, sorted names of the definitions the components refer to, for the pool to load at scene load
        void collectDefinitionNames(vector<Str<64>>& namesOut);

    private:
        /// Releases slots held by components that no longer exist. True when it released any.
        [[nodiscard]] bool releaseOrphanedSlots(Decals::DecalStore& store);

    private:
        /// Slots this system registered, so the slots of destroyed components can be released
        std::bitset<Decals::DecalStore::AUTHORED_SLOT_COUNT> _ownedSlots{};
        /// Components waiting for a slot in this sync, sorted by path before they register
        vector<DecalComponent*> _pendingRegistrations;
        U64 _reconciledGeneration{ U64_MAX };
        /// Some components found the authored slots full and register when one is released
        bool _awaitingSlots{ false };
        bool _reportedSlotsFull{ false };
    };

} // namespace Divide

#endif //DVD_DECAL_SYSTEM_H_
