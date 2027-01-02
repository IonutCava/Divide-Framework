/*
   Copyright (c) 2026 DIVIDE-Studio

   This file is part of DIVIDE Framework.
   SPDX-License-Identifier: MIT
*/

#pragma once
#ifndef DVD_DECAL_STORE_H_
#define DVD_DECAL_STORE_H_

#include "DecalTypes.h"

namespace Divide
{
struct CameraSnapshot;

namespace Decals
{
    /// A byte range of the record buffer (records first, then the definitions table) to upload
    struct UploadRange
    {
        size_t _offset{ 0u };
        size_t _size{ 0u };
    };

    struct ViewCullResult
    {
        /// Entries written to the visible list
        U32 _visible{ 0u };
        /// Decals that passed the frustum and distance tests but did not fit the visible cap
        U32 _capped{ 0u };
    };

    /// CPU side of the decal pool: slots, records, the definitions table, upload tracking and per-view culling.
    /// It owns no GPU resources, so every rule it implements is testable headless. Fixed storage only: nothing
    /// here allocates after construction.
    class DecalStore
    {
    public:
        /// Authored decals use slots [0, AUTHORED_SLOT_COUNT); the rest is reserved for the transient ring
        static constexpr U32 AUTHORED_SLOT_COUNT = Config::Decals::MAX_ACTIVE_DECALS - Config::Decals::MAX_TRANSIENT_DECALS;
        static constexpr size_t RECORDS_BYTES = sizeof( RecordGPU ) * Config::Decals::MAX_ACTIVE_DECALS;
        static constexpr size_t DEFINITIONS_BYTES = sizeof( DefinitionGPU ) * Config::Decals::MAX_DECAL_DEFINITIONS;
        static constexpr size_t BUFFER_BYTES = RECORDS_BYTES + DEFINITIONS_BYTES;
        /// Worst case: every other record and every other definition dirty
        static constexpr size_t MAX_UPLOAD_RANGES = ( Config::Decals::MAX_ACTIVE_DECALS + Config::Decals::MAX_DECAL_DEFINITIONS ) / 2u + 2u;

        /// Ring copies tracked per element, one dirty bit each
        static constexpr U32 MAX_RING_SLOTS = 8u;
        static constexpr U8 ALL_RING_SLOTS_DIRTY = 0xFFu;

        DecalStore() noexcept;

        [[nodiscard]] U16 addDefinition( const Definition& definition ) noexcept;
        [[nodiscard]] bool updateDefinition( U16 index, const Definition& definition ) noexcept;
        [[nodiscard]] U32 definitionCount() const noexcept { return _definitionCount; }

        /// Returns INVALID_SLOT when the authored slots are full, the placement names an unknown definition, or its size
        /// is not finite and positive on every axis. update() rejects the same placements and keeps the previous record.
        [[nodiscard]] U32 addAuthored( const Placement& placement ) noexcept;
        /// Updating a live transient preserves its original spawn time, lifetime and fade duration.
        /// The same game clock drives CPU expiry and the shader fade. A zero lifetime lasts until removal or eviction.
        [[nodiscard]] U32 addTransient( Placement placement, U32 gameTimeMS ) noexcept;
        void expireTransients( U32 gameTimeMS ) noexcept;
        void clearTransients() noexcept;
        PROPERTY_R( U32, transientCount, 0u );
        PROPERTY_R( U64, spawnedCount, 0u );
        PROPERTY_R( U64, evictedCount, 0u );

        [[nodiscard]] bool update( U32 slot, const Placement& placement ) noexcept;
        [[nodiscard]] bool remove( U32 slot ) noexcept;
        [[nodiscard]] bool isLive( U32 slot ) const noexcept;
        [[nodiscard]] U32 liveCount() const noexcept { return _liveCount; }
        [[nodiscard]] U32 freeAuthoredCount() const noexcept { return _freeAuthoredCount; }

        /// Every change marks its record or definition dirty for every ring slot, and a slot stays dirty until
        /// acknowledgeUploadRange confirms a write that fully covered it into that ring slot.
        /// Returns the merged ranges that are still dirty for ringSlot, written to rangesOut. Does not clear anything.
        /// Each range starts on a multiple of offsetAlignment and is widened to it, so partial buffer writes stay legal.
        /// When the ranges do not fit rangesOut, a single range covering the whole buffer is returned.
        [[nodiscard]] U32 collectUploadRanges( U32 ringSlot, size_t offsetAlignment, std::span<UploadRange> rangesOut ) const noexcept;

        /// Marks the records and definitions fully inside range as written to ringSlot. Elements the range only
        /// partly covers stay dirty. Call it only for ranges the GPU write actually accepted.
        void acknowledgeUploadRange( U32 ringSlot, const UploadRange& range ) noexcept;

        /// Frustum and distance cull for one view. Writes slot indices sorted lowest priority and oldest first; when
        /// more than visibleCap pass, the lowest-priority and oldest are dropped. scratch holds at least liveCount() entries.
        [[nodiscard]] ViewCullResult cullView( const CameraSnapshot& camera, U32 visibleCap, std::span<U64> scratch, std::span<U32> visibleOut ) const noexcept;

        [[nodiscard]] const RecordGPU& record( const U32 slot ) const noexcept { return _gpu._records[slot]; }
        [[nodiscard]] const DefinitionGPU& definitionGPU( const U16 index ) const noexcept { return _gpu._definitions[index]; }
        [[nodiscard]] const Placement& placement( const U32 slot ) const noexcept { return _placements[slot]; }

        /// Contiguous GPU image: records followed by the definitions table
        [[nodiscard]] const void* gpuData() const noexcept { return &_gpu; }

    private:
        void activate( U32 slot, const Placement& placement ) noexcept;
        void releaseTransient( U32 index ) noexcept;
        void markRecordDirty( U32 slot ) noexcept;
        void markDefinitionDirty( U16 index ) noexcept;
        void writeSlot( U32 slot, const Placement& placement ) noexcept;

        struct GPUImage
        {
            std::array<RecordGPU, Config::Decals::MAX_ACTIVE_DECALS> _records{};
            std::array<DefinitionGPU, Config::Decals::MAX_DECAL_DEFINITIONS> _definitions{};
        };
        static_assert(sizeof( GPUImage ) == BUFFER_BYTES, "The GPU image must have no padding between records and definitions");

        GPUImage _gpu{};

        std::array<Placement, Config::Decals::MAX_ACTIVE_DECALS> _placements{};
        std::array<Definition, Config::Decals::MAX_DECAL_DEFINITIONS> _definitions{};
        /// One bit per ring slot: set while that ring copy lacks the record's or definition's latest value.
        /// Everything starts dirty so the first write to each ring copy sends the whole image.
        std::array<U8, Config::Decals::MAX_ACTIVE_DECALS> _recordDirtyRingSlots{};
        std::array<U8, Config::Decals::MAX_DECAL_DEFINITIONS> _definitionDirtyRingSlots{};
        /// Spawn order, so ties in priority keep the newest
        std::array<U32, Config::Decals::MAX_ACTIVE_DECALS> _sequence{};
        std::array<F32, Config::Decals::MAX_ACTIVE_DECALS> _radius{};
        /// Dense list of live slots and each slot's position in it (INVALID_SLOT when free)
        std::array<U32, Config::Decals::MAX_ACTIVE_DECALS> _live{};
        std::array<U32, Config::Decals::MAX_ACTIVE_DECALS> _livePosition{};
        std::array<U32, AUTHORED_SLOT_COUNT> _freeAuthored{};

        /// From the head, free slots precede live slots in oldest-to-newest order.
        /// Links are relative to AUTHORED_SLOT_COUNT so arbitrary removals need no compaction.
        struct RingLinks
        {
            U32 _next;
            U32 _previous;
        };
        std::array<RingLinks, Config::Decals::MAX_TRANSIENT_DECALS> _ring{};
        U32 _head{ 0u };
        U32 _liveCount{ 0u };
        U32 _freeAuthoredCount{ 0u };
        U32 _nextSequence{ 0u };
        U32 _definitionCount{ 0u };
    };

} // namespace Decals
} // namespace Divide

#endif //DVD_DECAL_STORE_H_
