// Copyright (c) 2026 DIVIDE-Studio

#pragma once

#include "ECS/Components/Headers/EditorComponent.h"
#include "Editor/Headers/EditorCameraControl.h"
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

        [[nodiscard]] Camera* find() const
        {
            Camera* camera = Camera::FindCamera( _nameHash );
            return camera != nullptr && camera->getGUID() == _guid ? camera : nullptr;
        }

        template<typename Value, typename Writer>
            requires std::is_empty_v<Writer>
        [[nodiscard]] auto setter( Writer ) const
        {
            return [*this]( const void* data, void* )
            {
                if ( Camera* camera = find() )
                {
                    Writer{}( *camera, *static_cast<const Value*>(data) );
                }
            };
        }
    };

    /// Needs the field's data pointer. The field shows the new value, or what the writer returns
    template<typename Value, typename Writer>
        requires std::is_empty_v<Writer>
    void BindCameraField( EditorComponentField& field, const CameraEditTarget& target, Writer )
    {
        field._undoOwnerGUID = target._guid;
        field._userData      = field._data;

        field._dataSetter = [target]( const void* data, void* shownOut )
        {
            Camera* camera = target.find();
            if ( camera == nullptr )
            {
                return;
            }

            const Value value = *static_cast<const Value*>( data );
            if constexpr ( std::is_void_v<std::invoke_result_t<Writer, Camera&, const Value&>> )
            {
                Writer{}( *camera, value );
                *static_cast<Value*>( shownOut ) = value;
            }
            else
            {
                *static_cast<Value*>( shownOut ) = Writer{}( *camera, value );
            }
        };

        field._undoDataSetterFactory = [target]( const void*, const void* )
        {
            return [target]( const void* data )
            {
                target.setter<Value>( Writer{} )( data, nullptr );
            };
        };
    }

    /// Needs the field's data pointer. Edits are clamped to the limits.
    /// Undo brings back the value from before the edit, whatever it was
    template<CameraLensField Lens>
    void BindCameraLensField( EditorComponentField& field, const CameraEditTarget& target )
    {
        field._undoOwnerGUID = target._guid;
        field._userData      = field._data;

        field._dataSetter = [target]( const void* data, void* shownOut )
        {
            if ( Camera* camera = target.find() )
            {
                SetCameraLens( *camera, Lens, *static_cast<const F32*>( data ) );
                *static_cast<F32*>( shownOut ) = CameraLens( *camera, Lens );
            }
        };

        field._undoDataSetterFactory = [target]( const void* oldValue, [[maybe_unused]] const void* newValue )
        {
            return [target, original = *static_cast<const F32*>( oldValue )]( const void* data )
            {
                Camera* camera = target.find();
                if ( camera == nullptr )
                {
                    return;
                }

                const F32 value = *static_cast<const F32*>( data );
                if ( value == original )
                {
                    RestoreCameraLens( *camera, Lens, value );
                }
                else
                {
                    SetCameraLens( *camera, Lens, value );
                }
            };
        };
    }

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
