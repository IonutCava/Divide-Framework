// Copyright (c) 2026 DIVIDE-Studio

#pragma once

#include "SceneGraphNode.h"

namespace Divide
{
    /// What the scene graph has to be told about a node after its queued events have been drained.
    /// A node drains all of its events together, so these accumulate into a mask and are applied
    /// once per drain instead of once per event.
    enum class NodeNotification : U8
    {
        NONE = 0u,
        /// Bounds, active state or animation clip changed: shadow volumes, collisions, dirty-flush and the editor gizmo care
        SPATIAL_CHANGED = toBit( 0u ),
        /// The change moves the rendered pose on every frame until the next simulation tick
        POSE_INTERPOLATES = toBit( 1u ),
        /// The world transform changed: static bounds, probes and scene dirty-flush care
        MOVED = toBit( 2u ),
        /// A shader finished compiling: the node can now draw, which probes and shadow maps need to know. Nothing moved.
        SHADER_READY = toBit( 3u ),
        /// An animated node shows another pose inside the same bounds: shadow maps and world AO care
        POSED = toBit( 4u )
    };

    [[nodiscard]] constexpr U8 MaskOf( const NodeNotification first, const NodeNotification second, const NodeNotification third = NodeNotification::NONE ) noexcept
    {
        return to_U8( to_base( first ) | to_base( second ) | to_base( third ) );
    }

    /// Notifications a single event raises. Events that only feed components raise none.
    [[nodiscard]] constexpr U8 NotificationsForEvent( const ECS::CustomEvent& evt ) noexcept
    {
        switch ( evt._type )
        {
            case ECS::CustomEvent::Type::TransformUpdated:
                return MaskOf( NodeNotification::MOVED, NodeNotification::SPATIAL_CHANGED, NodeNotification::POSE_INTERPOLATES );
            case ECS::CustomEvent::Type::AnimationUpdated:
                return evt._flag == 1u ? MaskOf( NodeNotification::POSED, NodeNotification::POSE_INTERPOLATES )
                                       : to_base( NodeNotification::POSED );
            case ECS::CustomEvent::Type::BoundsUpdated:
            case ECS::CustomEvent::Type::AnimationChanged:
            case ECS::CustomEvent::Type::AnimationReSync:
                return to_base( NodeNotification::SPATIAL_CHANGED );
            case ECS::CustomEvent::Type::EntityFlagChanged:
            {
                const SceneGraphNode::Flags flag = static_cast<SceneGraphNode::Flags>(evt._flag);
                return (flag == SceneGraphNode::Flags::ACTIVE || flag == SceneGraphNode::Flags::LOADING)
                           ? to_base( NodeNotification::SPATIAL_CHANGED )
                           : to_base( NodeNotification::NONE );
            }
            case ECS::CustomEvent::Type::NewShaderReady:
                return to_base( NodeNotification::SHADER_READY );
            default: break;
        }
        return to_base( NodeNotification::NONE );
    }

    struct NodeNotifications
    {
        U8 _mask = to_base( NodeNotification::NONE );
        /// Events that asked for a spatial change before coalescing, for the [PerfMetrics] sceneGraph counters
        U32 _spatialRequests = 0u;

        constexpr void add( const ECS::CustomEvent& evt ) noexcept
        {
            const U8 raised = NotificationsForEvent( evt );
            if ( (raised & to_base( NodeNotification::SPATIAL_CHANGED )) != 0u )
            {
                ++_spatialRequests;
            }
            _mask |= raised;
        }

        [[nodiscard]] constexpr bool has( const NodeNotification notification ) const noexcept
        {
            return (_mask & to_base( notification )) != 0u;
        }
    };
}
