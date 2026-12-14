// Copyright (c) 2026 DIVIDE-Studio
#pragma once

#include "Core/Headers/RenderSmokeTest.h"

namespace Divide::GIPrototype
{
    inline U32 Setting( const char* key, const U32 fallback )
    {
        const char* value = SDL_getenv( key );
        return value ? to_U32( std::atoi( value ) ) : fallback;
    }

    inline U32 Tier()
    {
        static const U32 tier = RenderSmokeTest::Enabled() ? std::min( 3u, Setting( "DVD_GI", 0u ) ) : 0u;
        return tier;
    }

    inline U32 Grid()
    {
        return std::clamp( Setting( "DVD_GI_GRID", 4u + 4u * Tier() ), 4u, 16u ) & ~3u;
    }

    inline U32 Count()
    {
        return Grid() * Grid() * Grid() * 5u;
    }

    inline U32 ProbeBufferElements()
    {
        // Two display headers, one sun record per history and three uint4s per cube.
        return 4u + 2u * 3u * Count();
    }

    struct World
    {
        vector<U32> cells;
        std::array<F32, 256 * 256> heights{};
        std::array<U8, 256 * 256> trees{};
        U32 dimension = 0;
        F32 cellSize = 0.f;
        std::atomic_bool ready = false;
    };

    inline World& Data()
    {
        static World world;
        return world;
    }
}
