// Copyright (c) 2026 DIVIDE-Studio

#pragma once

#include "ECS/Components/Headers/EditorComponent.h"
#include "Graphs/Headers/SceneGraphNode.h"
#include "Rendering/Camera/Headers/Camera.h"

namespace Divide
{
    /// Capture undo before the setter replaces the current value. An open combo may have no selection.
    template<typename RegisterUndo>
    [[nodiscard]] bool ApplyDropdownSelection( EditorComponentField& fieldInOut,
                                               const U32 current,
                                               const std::optional<U32> selection,
                                               RegisterUndo&& registerUndo )
    {
        if ( !selection || *selection == current || fieldInOut._readOnly )
        {
            return false;
        }

        registerUndo( current, *selection );
        fieldInOut.set( *selection );
        return true;
    }

    struct CameraEditTarget
    {
        U64 _nameHash;
        I64 _guid;

        template<typename Value, typename Writer>
            requires std::is_empty_v<Writer>
        [[nodiscard]] auto setter( Writer ) const
        {
            return [*this]( const void* data, void* )
            {
                if ( Camera* camera = Camera::FindCamera( _nameHash ); camera != nullptr && camera->getGUID() == _guid )
                {
                    Writer{}( *camera, *static_cast<const Value*>(data) );
                }
            };
        }
    };

    /// A node whose parent can move stays dynamic
    inline void SetUsageUnderParent( SceneGraphNode& node, const NodeUsageContext usage )
    {
        const SceneGraphNode* parent = node.parent();
        if ( usage == NodeUsageContext::NODE_DYNAMIC || parent == nullptr || parent->usageContext() == NodeUsageContext::NODE_STATIC )
        {
            node.changeUsageContext( usage );
        }
    }

    [[nodiscard]] inline FColour3 WithEmissiveStrength( const FColour3& colour, const F32 requested ) noexcept
    {
        const F32 strength = std::max( requested, 0.f );
        const F32 previous = std::max( { colour.r, colour.g, colour.b } );
        if ( previous <= 0.f )
        {
            return FColour3{ strength };
        }

        const auto scaled = [previous, strength]( const F32 channel )
        {
            return to_F32( (to_D64( channel ) / previous) * strength );
        };
        return FColour3{ scaled( colour.r ), scaled( colour.g ), scaled( colour.b ) };
    }
}
