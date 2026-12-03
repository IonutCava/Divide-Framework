// Copyright (c) 2026 DIVIDE-Studio

#pragma once

#include <EASTL/fixed_vector.h>

namespace Divide::GFX
{
    namespace CommandMemory
    {
        struct Stats
        {
            size_t _heapAllocations;
            size_t _liveBytes;
            size_t _retainedBytes;
        };

        [[nodiscard]] void* Acquire( size_t bytes );
        void Release( void* block, size_t bytes ) noexcept;
        void EndFrame() noexcept;
        void Trim() noexcept;
        [[nodiscard]] Stats GetStats() noexcept;
    }

    class CommandMemoryAllocator
    {
      public:
        explicit CommandMemoryAllocator( const char* = nullptr ) noexcept {}
        CommandMemoryAllocator( const CommandMemoryAllocator&, const char* ) noexcept {}

        [[nodiscard]] void* allocate( size_t bytes, int flags = 0 );
        [[nodiscard]] void* allocate( size_t bytes, size_t alignment, size_t offset, int flags = 0 );
        void deallocate( void* block, size_t bytes ) noexcept;

        [[nodiscard]] const char* get_name() const noexcept { return "CommandMemory"; }
        void set_name( const char* ) noexcept {}

        bool operator==( const CommandMemoryAllocator& ) const noexcept = default;
    };

    template<typename T, size_t InlineCount>
    using CommandPayloadVector = eastl::fixed_vector<T, InlineCount, true, CommandMemoryAllocator>;
}
