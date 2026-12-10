// Copyright (c) 2026 DIVIDE-Studio

#include "Headers/WarmupCounters.h"

namespace Divide::Warmup
{
    Counters& GetCounters() noexcept
    {
        static Counters s_counters;
        return s_counters;
    }
} // namespace Divide::Warmup
