// Copyright (c) 2026 DIVIDE-Studio

#include "Headers/HeatHazeSystem.h"

#include "Core/Headers/PlatformContext.h"
#include "ECS/Components/Headers/TransformComponent.h"
#include "Graphs/Headers/SceneGraphNode.h"
#include "Platform/Video/Headers/GFXDevice.h"

namespace Divide
{
    HeatHazeSystem::HeatHazeSystem( ECS::ECSEngine& parentEngine, PlatformContext& context )
        : PlatformContextComponent( context )
        , ECSSystem( parentEngine )
    {
    }

    void HeatHazeSystem::gatherVolumes( vector<HeatHaze::Volume>& volumesOut )
    {
        PROFILE_SCOPE_AUTO( Profiler::Category::Scene );

        refreshComponentCache();

        volumesOut.clear();
        volumesOut.reserve( _componentCache.size() );
        for ( const HeatHazeComponent* comp : _componentCache )
        {
            const SceneGraphNode* node = comp->parentSGN();
            const TransformComponent* transform = node->get<TransformComponent>();
            if ( !comp->enabled() || !node->hasFlag( SceneGraphNode::Flags::ACTIVE ) || transform == nullptr )
            {
                continue;
            }

            const HeatHazeSettings& settings = comp->settings();
            const float3& scale = transform->getWorldScale();

            HeatHaze::Volume volume{};
            volume._orientation = transform->getWorldOrientation();
            volume._centre      = transform->getWorldPosition();
            for ( U8 i = 0u; i < 3u; ++i )
            {
                volume._halfExtents[i] = 0.5f * std::max( settings.size()[i] * std::abs( scale[i] ), Config::HeatHaze::MIN_SIZE );
            }
            volume._strength     = settings.strength();
            volume._speed        = settings.speed();
            volume._rippleSize   = settings.rippleSize();
            volume._edgeSoftness = settings.edgeSoftness();
            volume._shape        = settings.shape();
            volumesOut.push_back( volume );

            if ( comp->showBounds() )
            {
                IM::OBBDescriptor descriptor;
                descriptor.colour = DefaultColours::DIVIDE_BLUE_U8;
                descriptor.box = OBB( volume._centre,
                                      volume._halfExtents,
                                      { volume._orientation * WORLD_X_AXIS,
                                        volume._orientation * WORLD_Y_AXIS,
                                        volume._orientation * WORLD_Z_AXIS } );
                context().gfx().debugDrawOBB( node->getGUID(), descriptor );
            }
        }
    }

} // namespace Divide
