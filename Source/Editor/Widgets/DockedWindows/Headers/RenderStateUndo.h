// Copyright (c) 2026 DIVIDE-Studio

#pragma once

#include "Geometry/Material/Headers/Material.h"

namespace Divide
{
    /// Call it before the edit, as undo also restores whether the property had been set by hand
    [[nodiscard]] inline auto RenderStateUndoSetter( Material* material, const RenderStagePass pass, const auto property )
    {
        RenderStateBlock blockBefore = material->getOrCreateRenderStateBlock( pass );
        const auto valueBefore       = std::invoke( property, blockBefore );
        const U32  editedBefore      = material->editedRenderStateFields( pass );
        return [material, pass, property, valueBefore, editedBefore]( const auto value )
        {
            RenderStateBlock block = material->getOrCreateRenderStateBlock( pass );
            auto& field = std::invoke( property, block );
            field = static_cast<std::remove_reference_t<decltype( field )>>(value);
            const U32 keptEdits = field == valueBefore ? editedBefore : 0u;
            material->setRenderStateBlock( block, pass._stage, pass._passType, pass._variant, keptEdits );
        };
    }
}
