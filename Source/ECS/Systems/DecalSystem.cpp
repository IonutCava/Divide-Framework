// Copyright (c) 2026 DIVIDE-Studio

#include "Headers/DecalSystem.h"
#include "Scenes/Headers/SelectionPickingCore.h"

#include "ECS/Components/Headers/TransformComponent.h"
#include "Editor/Headers/DecalDefinitionPicker.h"
#include "Graphs/Headers/SceneGraphNode.h"
#include "Platform/Video/Headers/GFXDevice.h"
#include "Platform/Video/Headers/IMPrimitiveDescriptors.h"
#include "Rendering/Decals/Headers/DecalPool.h"

namespace Divide
{
    namespace
    {
        [[nodiscard]] OBB PlacementBox( const DecalComponent& comp )
        {
            const TransformComponent* const transform = comp.parentSGN()->get<TransformComponent>();
            const quatf&  orientation = transform->getWorldOrientation();
            const float3& scale       = transform->getWorldScale();
            const float3  size        = comp.settings().size() * float3{ std::abs( scale.x ), std::abs( scale.y ), std::abs( scale.z ) };
            const OBB::OBBAxis axes
            {
                Normalized( orientation * WORLD_X_AXIS ),
                Normalized( orientation * WORLD_Y_AXIS ),
                Normalized( orientation * WORLD_Z_AXIS )
            };
            return OBB( transform->getWorldPosition(), size * 0.5f, axes );
        }

        [[nodiscard]] bool WantsSlot( const DecalComponent& comp ) noexcept
        {
            return comp.enabled() && comp.parentSGN()->hasFlag( SceneGraphNode::Flags::ACTIVE );
        }
    }

    DecalSystem::DecalSystem( ECS::ECSEngine& parentEngine )
        : ECSSystem( parentEngine )
    {
        _pendingRegistrations.reserve( Decals::DecalStore::AUTHORED_SLOT_COUNT );
    }

    void DecalSystem::prepareDefinitionPicker()
    {
        if ( !_picker )
        {
            _picker = std::make_unique<DecalDefinitionPicker>();
        }
        _pickBoxes.reserve( Decals::DecalStore::AUTHORED_SLOT_COUNT );
        _picker->rescan();
        refreshComponentCache();
        _picker->sync( _componentCache, _componentsGeneration );
    }

    DecalSystem::~DecalSystem() = default;

    void DecalSystem::syncToPool( DecalPool& pool )
    {
        PROFILE_SCOPE_AUTO( Profiler::Category::Scene );

        refreshComponentCache();

        if constexpr ( Config::Build::ENABLE_EDITOR )
        {
            if ( _picker )
            {
                _picker->sync( _componentCache, _componentsGeneration );
            }
        }

        if ( !pool.enabled() )
        {
            return;
        }

        Decals::DecalStore& store = pool.store();

        if ( pool.definitionGeneration() != _definitionGeneration )
        {
            // New definitions arrived: components that could not resolve theirs try again
            _definitionGeneration = pool.definitionGeneration();
            for ( DecalComponent* comp : _componentCache )
            {
                if ( DecalComponent::Attorney::definition( *comp ) == Decals::INVALID_DEFINITION )
                {
                    DecalComponent::Attorney::MarkDirty( *comp );
                }
            }
        }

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
                const Str<64>& name = comp.settings().definitionName();
                if ( name.empty() )
                {
                    // A component the editor just added has no definition yet
                    return false;
                }
                definition = pool.findDefinition( name );
                if ( definition == Decals::INVALID_DEFINITION )
                {
                    if constexpr ( Config::Build::ENABLE_EDITOR )
                    {
                        // The editor loads definitions the scene did not start with; the decal draws once its definition arrives
                        if ( pool.requestDefinition( name ) )
                        {
                            return false;
                        }
                    }

                    bool& reported = DecalComponent::Attorney::reportedMissingDefinition( comp );
                    if ( !reported )
                    {
                        reported = true;
                        if constexpr ( Config::Build::ENABLE_EDITOR )
                        {
                            Console::errorfn( "DecalSystem: node [ {} ] names decal definition [ {} ], but the scene already holds {} definitions; the decal is not drawn",
                                              comp.parentSGN()->name(),
                                              name,
                                              Config::Decals::MAX_DECAL_DEFINITIONS );
                        }
                        else
                        {
                            Console::errorfn( "DecalSystem: node [ {} ] names decal definition [ {} ], which the scene did not load; the decal is not drawn",
                                              comp.parentSGN()->name(), name );
                        }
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
            // A decal box cannot shear, so under a rotated parent with non-uniform scale the box only approximates the node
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
                         return Decals::RegistrationOrderLess( lhs->parentSGN(), rhs->parentSGN() );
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

    std::span<const EditorPickBox> DecalSystem::editorPickBoxes()
    {
        refreshComponentCache();
        _pickBoxes.clear();
        for ( DecalComponent* comp : _componentCache )
        {
            if ( WantsSlot( *comp ) )
            {
                _pickBoxes.push_back( { PlacementBox( *comp ), comp->parentSGN() } );
            }
        }
        return _pickBoxes;
    }

    void DecalSystem::drawSelectedBoxes( GFXDevice& gfxInOut, const bool editMode )
    {
        PROFILE_SCOPE_AUTO( Profiler::Category::Scene );

        // Other debug primitives use a GUID plus a small offset, so negative IDs cannot collide with them
        const auto debugID = []( const I64 guid, const I64 part ) noexcept
        {
            return -( guid * 2 + part ) - 1;
        };
        // The selection colours the rendering component uses for its own gizmo
        const UColour4 colour = editMode ? UColour4( 255, 255, 255, 255 ) : UColour4( 64, 255, 128, 255 );

        refreshComponentCache();
        for ( const DecalComponent* comp : _componentCache )
        {
            const SceneGraphNode* const node = comp->parentSGN();
            if ( !node->hasFlag( SceneGraphNode::Flags::SELECTED ) )
            {
                continue;
            }

            IM::OBBDescriptor box{};
            box.box    = PlacementBox( *comp );
            box.colour = colour;
            gfxInOut.debugDrawOBB( debugID( node->getGUID(), 0 ), box );

            // An arrowhead from the centre to the back face: the decal projects along -Z
            const float3 position = box.box.position();
            const float3 axisZ    = box.box.axis()[2];
            const float3 size     = box.box.size();
            IM::ConeDescriptor direction{};
            direction.root      = position - axisZ * ( size.z * 0.5f );
            direction.direction = axisZ;
            direction.length    = size.z * 0.5f;
            direction.radius    = 0.15f * std::min( size.x, size.y );
            direction.colour    = colour;
            gfxInOut.debugDrawCone( debugID( node->getGUID(), 1 ), direction );
        }
    }

    void DecalSystem::collectDefinitionNames( vector<Str<64>>& namesOut )
    {
        refreshComponentCache();

        namesOut.clear();
        namesOut.reserve( _componentCache.size() );
        for ( const DecalComponent* comp : _componentCache )
        {
            namesOut.push_back( comp->settings().definitionName() );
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
