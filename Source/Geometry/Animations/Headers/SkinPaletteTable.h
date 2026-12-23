// Copyright (c) 2026 DIVIDE-Studio

#pragma once
#ifndef DVD_ANIMATION_SKIN_PALETTE_TABLE_H_
#define DVD_ANIMATION_SKIN_PALETTE_TABLE_H_

namespace Divide
{
    struct DualQuaternion;
} // namespace Divide

namespace Divide::Animation
{
    /// Every skin palette drawn in one frame, packed for one GPU buffer. The skinning shader reads a palette by its offset, so it
    /// does not know which clip or character it belongs to. Offsets count vec4 values and change every frame.
    /// Not thread safe.
    class SkinPaletteTable
    {
    public:
        static constexpr U32 INVALID_OFFSET = U32_MAX;

        /// Forgets every palette but keeps the memory
        void beginFrame() noexcept;

        /// Returns the offset of the palette. A palette is identified by its storage: adding the same storage again in one frame
        /// returns the first offset, so its contents must not change until the next beginFrame call.
        [[nodiscard]] U32 add( std::span<const mat4<F32>> palette );
        [[nodiscard]] U32 add( std::span<const DualQuaternion> palette );
        /// A palette that leaves every vertex in its bind pose
        [[nodiscard]] U32 addBindPose( U32 entryCount, bool useDualQuaternions );

        /// Changes with every beginFrame call and is never zero
        [[nodiscard]] U64 frame() const noexcept { return _frame; }
        [[nodiscard]] std::span<const float4> data() const noexcept { return { _data.data(), _data.size() }; }

    private:
        struct Entry
        {
            const void* _source{ nullptr };
            U64         _frame{ 0u };
            U32         _offset{ 0u };
        };

        [[nodiscard]] U32 add( const void* source, size_t byteSize );
        [[nodiscard]] Entry& find( const void* source ) noexcept;
        void growEntries();

        vector<float4> _data;
        /// Open addressing hash table. An entry from an earlier frame counts as free, so a new frame clears nothing.
        vector<Entry> _entries;
        U64 _frame{ 1u };
        size_t _entryCount{ 0u };
    };

} // namespace Divide::Animation

#endif //DVD_ANIMATION_SKIN_PALETTE_TABLE_H_
