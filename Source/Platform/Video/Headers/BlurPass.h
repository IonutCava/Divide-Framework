// Copyright (c) 2026 DIVIDE-Studio
// Copyright (c) 2009-2026 Ionut Cava

#pragma once

#include "PushConstants.h"

namespace Divide::GFX
{
    class CommandBuffer;

    /// Sends the pass's push constants, then draws the fullscreen triangle that reads them
    void RecordBlurDrawCommands( CommandBuffer& buffer, const PushConstantsStruct& pushData );
}
