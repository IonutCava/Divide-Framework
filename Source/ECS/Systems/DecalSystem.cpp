// Copyright (c) 2026 DIVIDE-Studio

#include "Headers/DecalSystem.h"

#include "ECS/Components/Headers/TransformComponent.h"
#include "Graphs/Headers/SceneGraphNode.h"
#include "Rendering/Decals/Headers/DecalPool.h"

namespace Divide
{
    namespace
    {
        [[nodiscard]] size_t NodeDepth( const SceneGraphNode* node ) noexcept
        {
            size_t depth = 0u;
            for ( const SceneGraphNode* parent = node->parent(); parent != nullptr; parent = parent->parent() )
            {
                ++depth;
            }
            return depth;
        }

        [[nodiscard]] const SceneGraphNode* AncestorAtDepth( const SceneGraphNode* node, size_t nodeDepth, const size_t depth ) noexcept
        {
            for ( ; nodeDepth > depth; --nodeDepth )
            {
                node = node->parent();
            }
            return node;
        }

        /// Orders nodes by their name paths from the root, one path element at a time, without building the paths.
        /// Different nodes with equal paths compare equal.
        [[nodiscard]] bool PathLess( const SceneGraphNode* lhs, const SceneGraphNode* rhs ) noexcept
        {
            if ( lhs == rhs )
            {
                return false;
            }

            const size_t lhsDepth = NodeDepth( lhs );
            const size_t rhsDepth = NodeDepth( rhs );
            const size_t commonDepth = std::min( lhsDepth, rhsDepth );

            // Path elements are equal down to the deepest common ancestor, so start one level below it
            size_t ancestorDepth = commonDepth;
            const SceneGraphNode* lhsAncestor = AncestorAtDepth( lhs, lhsDepth, commonDepth );
            const SceneGraphNode* rhsAncestor = AncestorAtDepth( rhs, rhsDepth, commonDepth );
            while ( lhsAncestor != rhsAncestor )
            {
                lhsAncestor = lhsAncestor->parent();
                rhsAncestor = rhsAncestor->parent();
                --ancestorDepth;
            }

            for ( size_t depth = ancestorDepth + 1u; depth <= commonDepth; ++depth )
            {
                const std::string_view lhsName{ AncestorAtDepth( lhs, lhsDepth, depth )->name() };
                const std::string_view rhsName{ AncestorAtDepth( rhs, rhsDepth, depth )->name() };
                if ( lhsName != rhsName )
                {
                    return lhsName < rhsName;
                }
            }

            return lhsDepth < rhsDepth;
        }

        [[nodiscard]] bool WantsSlot( const DecalComponent& comp ) noexcept
        {
            return comp.enabled() && comp.parentSGN()->hasFlag( SceneGraphNode::Flags::ACTIVE );
        }
    }

    DecalSystem::DecalSystem( ECS::ECSEngine& parentEngine )
        : ECSSystem( parentEngine )
    {
    }

    DecalSystem::~DecalSystem() = default;

    void DecalSystem::syncToPool( DecalPool& pool )
    {
        PROFILE_SCOPE_AUTO( Profiler::Category::Scene );

        if ( !pool.enabled() )
        {
            return;
        }

        Decals::DecalStore& store = pool.store();

        refreshComponentCache();

        bool slotReleased = false;
        if ( _reconciledGeneration != _componentsGeneration )
        {
            slotReleased = releaseOrphanedSlots( store );
            _reconciledGeneration = _componentsGeneration;
        }

        const auto releaseSlot = [&]( DecalComponent& comp )
        {
            U32& slot = DecalComponent::Attorney::slot( comp );
            if ( slot != Decals::INVALID_SLOT )
            {
                auto ret = store.remove( slot );
                DIVIDE_UNUSED( ret );
                _ownedSlots.reset( slot );
                slot = Decals::INVALID_SLOT;
                slotReleased = true;
            }
        };

        // Fills placementOut from the component and its node. False when the component has no definition to draw with.
        const auto buildPlacement = [&]( DecalComponent& comp, Decals::Placement& placementOut ) -> bool
        {
            U16& definition = DecalComponent::Attorney::definition( comp );
            if ( definition == Decals::INVALID_DEFINITION )
            {
                definition = pool.findDefinition( comp.settings().definitionName() );
                if ( definition == Decals::INVALID_DEFINITION )
                {
                    bool& reported = DecalComponent::Attorney::reportedMissingDefinition( comp );
                    if ( !reported )
                    {
                        reported = true;
                        Console::errorfn( "DecalSystem: node [ {} ] names decal definition [ {} ], which the scene did not load; the decal is not drawn",
                                          comp.parentSGN()->name(),
                                          comp.settings().definitionName() );
                    }
                    return false;
                }
            }

            const TransformComponent* transform = comp.parentSGN()->get<TransformComponent>();
            const quatf& orientation = transform->getWorldOrientation();
            const float3& scale = transform->getWorldScale();
            const Decals::DefinitionAsset& asset = pool.definitionAsset( definition );

            placementOut = {};
            placementOut._uvScaleOffset = Decals::SheetCellUVScaleOffset( asset._sheetColumns, asset._sheetRows, comp.settings().variant() );
            placementOut._position = transform->getWorldPosition();
            placementOut._axisX = Normalized( orientation * WORLD_X_AXIS );
            placementOut._axisY = Normalized( orientation * WORLD_Y_AXIS );
            placementOut._axisZ = Normalized( orientation * WORLD_Z_AXIS );
            placementOut._size = comp.settings().size() * float3{ std::abs( scale.x ), std::abs( scale.y ), std::abs( scale.z ) };
            placementOut._tint = comp.settings().tint();
            placementOut._opacity = comp.settings().opacity();
            placementOut._definition = definition;
            return true;
        };

        _pendingRegistrations.clear();

        Decals::Placement placement{};
        for ( DecalComponent* comp : _componentCache )
        {
            if ( !DecalComponent::Attorney::takeDirty( *comp ) )
            {
                continue;
            }

            if ( !WantsSlot( *comp ) )
            {
                releaseSlot( *comp );
                continue;
            }

            const U32 slot = DecalComponent::Attorney::slot( *comp );
            if ( slot == Decals::INVALID_SLOT )
            {
                _pendingRegistrations.push_back( comp );
                continue;
            }

            // A placement the store rejects, such as one from a node scaled to zero, hides the decal until its next change
            if ( !buildPlacement( *comp, placement ) || !store.update( slot, placement ) )
            {
                releaseSlot( *comp );
            }
        }

        if ( _awaitingSlots && slotReleased )
        {
            // Components that found the slots full wait for a free one: queue every unregistered component again,
            // including this sync's new ones, so they keep their path order
            _awaitingSlots = false;
            _pendingRegistrations.clear();
            for ( DecalComponent* comp : _componentCache )
            {
                if ( DecalComponent::Attorney::slot( *comp ) == Decals::INVALID_SLOT && WantsSlot( *comp ) )
                {
                    _pendingRegistrations.push_back( comp );
                }
            }
        }

        if ( _pendingRegistrations.empty() )
        {
            return;
        }

        eastl::sort( _pendingRegistrations.begin(),
                     _pendingRegistrations.end(),
                     []( const DecalComponent* lhs, const DecalComponent* rhs ) noexcept
                     {
                         return PathLess( lhs->parentSGN(), rhs->parentSGN() );
                     } );

        for ( DecalComponent* comp : _pendingRegistrations )
        {
            if ( !buildPlacement( *comp, placement ) )
            {
                continue;
            }

            if ( store.freeAuthoredCount() == 0u )
            {
                _awaitingSlots = true;
                if ( !_reportedSlotsFull )
                {
                    _reportedSlotsFull = true;
                    Console::errorfn( "DecalSystem: all {} authored decal slots are in use; further decals are not drawn until slots free up",
                                      Decals::DecalStore::AUTHORED_SLOT_COUNT );
                }
                break;
            }

            // The store rejects placements such as one from a node scaled to zero; the decal waits for its next change
            const U32 slot = store.addAuthored( placement );
            if ( slot == Decals::INVALID_SLOT )
            {
                continue;
            }

            DecalComponent::Attorney::slot( *comp ) = slot;
            _ownedSlots.set( slot );
        }
        _pendingRegistrations.clear();
    }

    void DecalSystem::collectDefinitionNames( vector<Str<64>>& namesOut )
    {
        refreshComponentCache();

        namesOut.clear();
        namesOut.reserve( _componentCache.size() );
        for ( const DecalComponent* comp : _componentCache )
        {
            if ( !comp->settings().definitionName().empty() )
            {
                namesOut.push_back( comp->settings().definitionName() );
            }
        }

        const auto nameLess = []( const Str<64>& lhs, const Str<64>& rhs ) noexcept
        {
            return std::string_view{ lhs } < std::string_view{ rhs };
        };
        const auto nameEqual = []( const Str<64>& lhs, const Str<64>& rhs ) noexcept
        {
            return std::string_view{ lhs } == std::string_view{ rhs };
        };
        eastl::sort( namesOut.begin(), namesOut.end(), nameLess );
        namesOut.erase( eastl::unique( namesOut.begin(), namesOut.end(), nameEqual ), namesOut.end() );
    }

    bool DecalSystem::releaseOrphanedSlots( Decals::DecalStore& store )
    {
        std::bitset<Decals::DecalStore::AUTHORED_SLOT_COUNT> referenced{};
        for ( DecalComponent* comp : _componentCache )
        {
            const U32 slot = DecalComponent::Attorney::slot( *comp );
            if ( slot != Decals::INVALID_SLOT )
            {
                referenced.set( slot );
            }
        }

        const std::bitset<Decals::DecalStore::AUTHORED_SLOT_COUNT> orphaned = _ownedSlots & ~referenced;
        if ( orphaned.none() )
        {
            return false;
        }

        for ( size_t slot = 0u; slot < orphaned.size(); ++slot )
        {
            if ( orphaned.test( slot ) )
            {
                auto ret = store.remove( to_U32( slot ) );
                DIVIDE_UNUSED( ret );
            }
        }
        _ownedSlots &= referenced;
        return true;
    }

} // namespace Divide
