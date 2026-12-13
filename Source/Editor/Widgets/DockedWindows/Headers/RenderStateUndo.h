// Copyright (c) 2026 DIVIDE-Studio

#pragma once

#include "Geometry/Material/Headers/Material.h"

namespace Divide
{
    [[nodiscard]] inline auto RenderStateUndoSetter( Material* material, const RenderStagePass pass, const auto property )
    {
        return [material, pass, property]( const auto value )
        {
            RenderStateBlock block = material->getOrCreateRenderStateBlock( pass );
            auto& field = std::invoke( property, block );
            field = static_cast<std::remove_reference_t<decltype( field )>>(value);
            material->setRenderStateBlock( block, pass._stage, pass._passType, pass._variant );
        };
    }
}
