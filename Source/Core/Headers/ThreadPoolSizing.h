// Copyright (c) 2026 DIVIDE-Studio

#pragma once

namespace Divide::ThreadPoolSizing
{
    constexpr U32 MIN_TOTAL_WORKERS = 16u;
    /// Covers every render stage's task and the extra recording lanes of one stage, usually shadows. Views of several stages
    /// that use lanes may still queue.
    constexpr U32 RENDER_WORKERS = 8u;
    /// The low-priority pool runs DDS cache conversions. Every conversion holds its source, filtered mips and encoded
    /// blocks, up to about 37 bytes per texel (about 150 MB for 2048 x 2048), so the pool is capped to bound peak memory.
    constexpr U32 MIN_LOW_PRIORITY_WORKERS = 2u;
    constexpr U32 MAX_LOW_PRIORITY_WORKERS = 4u;
    /// One more conversion worker for every this many hardware threads above MIN_TOTAL_WORKERS
    constexpr U32 LOW_PRIORITY_WORKER_THREAD_STEP = 8u;
    constexpr U32 RENDER_THREAD = 1u;
    constexpr U32 MIN_HIGH_PRIORITY_WORKERS = 4u;
    constexpr U32 MIN_ASSET_WORKERS = 4u;
    constexpr U32 MAX_ASSET_WORKERS = 8u;
    /// Startup and scene loads run the asset pool on up to half the hardware threads, capped here. See decision 0023.
    constexpr U32 MAX_LOAD_ASSET_WORKERS = 16u;

    struct Counts
    {
        U32 _asset;
        U32 _render;
        U32 _lowPriority;
        U32 _highPriority;
        /// Asset-loader threads created and run while a load is in progress; _asset of them run outside loads
        U32 _assetLoad;
    };

    [[nodiscard]] constexpr U32 LowPriorityWorkers( const U32 requestedTotal ) noexcept
    {
        const U32 extraThreads = requestedTotal > MIN_TOTAL_WORKERS ? requestedTotal - MIN_TOTAL_WORKERS : 0u;
        return std::min( MAX_LOW_PRIORITY_WORKERS, MIN_LOW_PRIORITY_WORKERS + extraThreads / LOW_PRIORITY_WORKER_THREAD_STEP );
    }

    /// Conversion workers above MIN_LOW_PRIORITY_WORKERS come out of the high-priority share, above its floor, so the
    /// thread count the frame pools compete with stays the same and no OS thread priority is needed.
    /// loadBoost sizes _assetLoad above _asset. It is ignored when the asset worker count is requested explicitly.
    [[nodiscard]] constexpr Counts Calculate( const U32 requestedTotal, const U32 requestedAssetWorkers = 0u, const bool loadBoost = false ) noexcept
    {
        const U32 total = std::max( requestedTotal, MIN_TOTAL_WORKERS );
        const U32 lowPriority = LowPriorityWorkers( requestedTotal );
        constexpr U32 reserved = RENDER_WORKERS + MIN_LOW_PRIORITY_WORKERS + RENDER_THREAD;
        const U32 availableForAssets = std::max( MIN_ASSET_WORKERS, total - reserved - MIN_HIGH_PRIORITY_WORKERS );
        const U32 desiredAssets = requestedAssetWorkers == 0u ? MAX_ASSET_WORKERS : requestedAssetWorkers;
        const U32 assets = std::min( availableForAssets, std::clamp( desiredAssets, MIN_ASSET_WORKERS, MAX_ASSET_WORKERS ) );
        const U32 loadAssets = loadBoost && requestedAssetWorkers == 0u
                             ? std::max( assets, std::min( MAX_LOAD_ASSET_WORKERS, requestedTotal / 2u ) )
                             : assets;

        return { assets, RENDER_WORKERS, lowPriority,
                 std::max( total - reserved - assets - ( lowPriority - MIN_LOW_PRIORITY_WORKERS ), MIN_HIGH_PRIORITY_WORKERS ),
                 loadAssets };
    }
}
