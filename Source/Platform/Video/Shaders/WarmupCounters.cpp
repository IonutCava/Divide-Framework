// Copyright (c) 2026 DIVIDE-Studio

#include "Headers/WarmupCounters.h"
#include "Headers/WarmupRevealGate.h"

namespace Divide::Warmup
{
    Counters& GetCounters() noexcept
    {
        static Counters s_counters;
        return s_counters;
    }

    RevealGate& GetRevealGate() noexcept
    {
        static RevealGate s_gate;
        return s_gate;
    }
} // namespace Divide::Warmup
