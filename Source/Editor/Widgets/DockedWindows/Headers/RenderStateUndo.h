// Copyright (c) 2026 DIVIDE-Studio

#pragma once

#include "ECS/Components/Headers/EditorComponent.h"
#include "Geometry/Material/Headers/Material.h"

namespace Divide
{
    /// Call it before the edit, as undo also restores whether the property had been set by hand
    [[nodiscard]] inline auto RenderStateUndoSetter( Material* material, const RenderStagePass pass, const auto property )
    {
        RenderStateBlock before    = material->getOrCreateRenderStateBlock( pass );
        const auto& valueBefore    = std::invoke( property, before );
        const U32 field            = FieldAt( before, &valueBefore );
        const bool setByHandBefore = ( material->editedRenderStateFields( pass ) & field ) != 0u;
        return [material, pass, property, oldValue = valueBefore, field, setByHandBefore, setByHandAfter = true]( const auto value ) mutable
        {
            RenderStateBlock block = material->getOrCreateRenderStateBlock( pass );
            auto& current = std::invoke( property, block );
            current = static_cast<std::remove_reference_t<decltype( current )>>( value );
            const bool undo = current == oldValue;
            if ( undo )
            {
                setByHandAfter = ( material->editedRenderStateFields( pass ) & field ) != 0u;
            }
            material->restoreRenderStateField( pass, block, field, undo ? setByHandBefore : setByHandAfter );
        };
    }

    /// The same for an EditorComponentField. Make the factory before the edit as well: the field calls it afterwards.
    template<typename T>
    [[nodiscard]] EditorComponentField::UndoSetterFactory RenderStateUndoFactory( Material* material, const RenderStagePass pass, T RenderStateBlock::* const property )
    {
        return [material, pass, property]( [[maybe_unused]] const void* oldValue, [[maybe_unused]] const void* newValue ) -> EditorComponentField::UndoSetter
        {
            return [material, pass, property]( const void* data )
            {
                RenderStateBlock block = material->getOrCreateRenderStateBlock( pass );
                block.*property = *static_cast<const T*>( data );
                material->setRenderStateBlock( block, pass._stage, pass._passType, pass._variant );
            };
        };
    }
}
