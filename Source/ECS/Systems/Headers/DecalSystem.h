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
    struct EditorPickBox;
    class DecalDefinitionPicker;
    class DecalPool;
    class GFXDevice;

    namespace Decals
    {
        namespace detail
        {
            template<typename Node>
            [[nodiscard]] size_t NodeDepth( const Node* node ) noexcept
            {
                size_t depth = 0u;
                for ( const Node* parent = node->parent(); parent != nullptr; parent = parent->parent() )
                {
                    ++depth;
                }
                return depth;
            }

            template<typename Node>
            [[nodiscard]] const Node* AncestorAtDepth( const Node* node, size_t nodeDepth, const size_t depth ) noexcept
            {
                for ( ; nodeDepth > depth; --nodeDepth )
                {
                    node = node->parent();
                }
                return node;
            }
        } // namespace detail

        /// The order authored decals register in: by the nodes' name paths from the root, compared one path element at a
        /// time, with a parent before its children. Different nodes with equal paths compare equal. Node provides parent()
        /// and name(). The paths are never built, so sorting does not allocate.
        template<typename Node>
        [[nodiscard]] bool RegistrationOrderLess( const Node* lhs, const Node* rhs ) noexcept
        {
            if ( lhs == rhs )
            {
                return false;
            }

            const size_t lhsDepth = detail::NodeDepth( lhs );
            const size_t rhsDepth = detail::NodeDepth( rhs );
            const size_t commonDepth = std::min( lhsDepth, rhsDepth );

            // Path elements are equal down to the deepest common ancestor, so start one level below it
            size_t ancestorDepth = commonDepth;
            const Node* lhsAncestor = detail::AncestorAtDepth( lhs, lhsDepth, commonDepth );
            const Node* rhsAncestor = detail::AncestorAtDepth( rhs, rhsDepth, commonDepth );
            while ( lhsAncestor != rhsAncestor )
            {
                lhsAncestor = lhsAncestor->parent();
                rhsAncestor = rhsAncestor->parent();
                --ancestorDepth;
            }

            for ( size_t depth = ancestorDepth + 1u; depth <= commonDepth; ++depth )
            {
                const std::string_view lhsName{ detail::AncestorAtDepth( lhs, lhsDepth, depth )->name() };
                const std::string_view rhsName{ detail::AncestorAtDepth( rhs, rhsDepth, depth )->name() };
                if ( lhsName != rhsName )
                {
                    return lhsName < rhsName;
                }
            }

            return lhsDepth < rhsDepth;
        }
    } // namespace Decals

    /// Moves authored decal components into the scene's DecalPool. Components only flag changes, because transform events
    /// arrive on worker threads; this system writes the store from one thread at a defined point of the fixed step.
    class DecalSystem final : public ECSSystem<DecalSystem, DecalComponent>
    {
        using Parent = ECSSystem<DecalSystem, DecalComponent>;

    public:
        explicit DecalSystem(ECS::ECSEngine& parentEngine);
        ~DecalSystem() override;

        /// Registers new and re-enabled components, updates changed ones and releases the slots of disabled and destroyed
        /// ones. Run it after the step's scene update and event queue. Components that register in the same sync do so in
        /// Decals::RegistrationOrderLess order, so overlapping decals of equal priority loaded with a scene stack the same way on
        /// every run, whatever order the loader created them in. A later registration, such as a re-enabled decal, stacks above
        /// the decals of equal priority already registered.
        void syncToPool(DecalPool& pool);

        /// Unique, sorted names of the definitions the components refer to, for the pool to load at scene load
        void collectDefinitionNames(vector<Str<64>>& namesOut);

        /// Discover picker entries at scene load, off the frame thread.
        void prepareDefinitionPicker();

        /// Valid until the next query or scene mutation.
        [[nodiscard]] std::span<const EditorPickBox> editorPickBoxes();

        /// Editor builds: draws the box and projection direction of every selected decal. Run it after syncToPool, so the
        /// box matches what the decal draws with. The debug primitives outlive a few frames, so once per fixed step is enough.
        void drawSelectedBoxes( GFXDevice& gfxInOut, bool editMode );

    private:
        /// Releases slots held by components that no longer exist. True when it released any.
        [[nodiscard]] bool releaseOrphanedSlots(Decals::DecalStore& store);

    private:
        /// Slots this system registered, so the slots of destroyed components can be released
        std::bitset<Decals::DecalStore::AUTHORED_SLOT_COUNT> _ownedSlots{};
        /// Components waiting for a slot in this sync, sorted by path before they register
        vector<DecalComponent*> _pendingRegistrations;
        vector<EditorPickBox> _pickBoxes;
        U64 _reconciledGeneration{ U64_MAX };
        std::unique_ptr<DecalDefinitionPicker> _picker;
        /// The pool's definition generation this system last resolved names against
        U32 _definitionGeneration{ 0u };
        /// Some components found the authored slots full and register when one is released
        bool _awaitingSlots{ false };
        bool _reportedSlotsFull{ false };
    };

} // namespace Divide

#endif //DVD_DECAL_SYSTEM_H_
