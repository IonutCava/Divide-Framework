// Copyright (c) 2026 DIVIDE-Studio

#include "Headers/CommandMemory.h"

#include <bit>

namespace Divide::GFX
{
    namespace
    {
        using namespace Config::CommandMemory;

        constexpr size_t classCount = MAX_CLASS_SHIFT - MIN_CLASS_SHIFT + 1u;
        constexpr auto alignment = std::align_val_t{ ALIGNMENT };

        struct DebugHeader
        {
            size_t _requestedBytes;
            bool _live;
        };

        static_assert( sizeof( DebugHeader ) <= ALIGNMENT );
        constexpr size_t headerBytes = Config::Build::IS_DEBUG_BUILD ? ALIGNMENT : 0u;

        struct SizeClassState
        {
            moodycamel::ConcurrentQueue<void*> _free{
                QUEUE_CAPACITY, 0u, std::max( MIN_QUEUE_PRODUCERS, to_size( std::thread::hardware_concurrency() ) + 1u )
            };
            std::atomic_size_t _live{ 0u };
            std::atomic_size_t _peak{ 0u };
            std::array<size_t, TRIM_WINDOW_FRAMES> _recentPeaks{};
        };

        // Explicit tail padding keeps each class on its own cache lines without implicit alignment padding (MSVC C4324).
        template<size_t PaddingBytes, bool HasPadding = (PaddingBytes > 0u)>
        struct alignas( ALIGNMENT ) PaddedSizeClass : SizeClassState
        {
            std::byte _padding[PaddingBytes];
        };

        template<size_t PaddingBytes>
        struct alignas( ALIGNMENT ) PaddedSizeClass<PaddingBytes, false> : SizeClassState
        {
        };

        using SizeClass = PaddedSizeClass<(ALIGNMENT - sizeof( SizeClassState ) % ALIGNMENT) % ALIGNMENT>;
        static_assert( sizeof( SizeClass ) % ALIGNMENT == 0u );

        struct Pool
        {
            std::array<SizeClass, classCount> _classes;
            std::atomic_size_t _heapAllocations{ 0u };
            std::atomic_size_t _liveBytes{ 0u };
            std::atomic_size_t _retainedBytes{ 0u };
            size_t _historyIndex{ 0u };
        };

        Pool& GetPool() noexcept
        {
            // Static command containers may release storage during process teardown.
            static Pool* const pool = new Pool;
            return *pool;
        }

        struct BlockClass
        {
            size_t _index;
            size_t _bytes;
        };

        BlockClass Classify( const size_t bytes ) noexcept
        {
            if ( bytes > std::numeric_limits<size_t>::max() - headerBytes )
            {
                DIVIDE_UNEXPECTED_CALL_MSG( "Command memory size overflow" );
            }
            const size_t footprint = bytes + headerBytes;
            const size_t shift = std::max( to_size( MIN_CLASS_SHIFT ), to_size( std::bit_width( footprint - 1u ) ) );
            if ( shift > MAX_CLASS_SHIFT )
            {
                return { classCount, footprint };
            }
            return { shift - MIN_CLASS_SHIFT, size_t{ 1u } << shift };
        }

        bool ReserveRetainedBytes( Pool& pool, const size_t bytes ) noexcept
        {
            size_t retained = pool._retainedBytes.load( std::memory_order_relaxed );
            while ( retained <= MAX_RETAINED_BYTES - bytes )
            {
                if ( pool._retainedBytes.compare_exchange_weak( retained, retained + bytes, std::memory_order_relaxed ) )
                {
                    return true;
                }
            }
            return false;
        }

        void TrimClass( Pool& pool, const size_t index, size_t count ) noexcept
        {
            const size_t bytes = size_t{ 1u } << ( index + MIN_CLASS_SHIFT );
            void* block = nullptr;
            while ( count > 0u && pool._classes[index]._free.try_dequeue( block ) )
            {
                pool._retainedBytes.fetch_sub( bytes, std::memory_order_relaxed );
                ::operator delete( block, alignment );
                --count;
            }
        }
    }

    void* CommandMemory::Acquire( const size_t bytes )
    {
        if ( bytes == 0u )
        {
            return nullptr;
        }

        Pool& pool = GetPool();
        const auto [index, footprint] = Classify( bytes );
        SizeClass* const sizeClass = index < classCount ? &pool._classes[index] : nullptr;
        void* block = nullptr;
        if ( sizeClass != nullptr && sizeClass->_free.try_dequeue( block ) )
        {
            pool._retainedBytes.fetch_sub( footprint, std::memory_order_relaxed );
            if constexpr ( headerBytes != 0u )
            {
                DIVIDE_ASSERT( !static_cast<DebugHeader*>( block )->_live );
            }
        }
        else
        {
            block = ::operator new( footprint, alignment );
            pool._heapAllocations.fetch_add( 1u, std::memory_order_relaxed );
        }
        if constexpr ( headerBytes != 0u )
        {
            std::construct_at( static_cast<DebugHeader*>( block ), DebugHeader{ bytes, true } );
        }

        pool._liveBytes.fetch_add( footprint, std::memory_order_relaxed );
        if ( sizeClass != nullptr )
        {
            const size_t live = sizeClass->_live.fetch_add( 1u, std::memory_order_relaxed ) + 1u;
            size_t peak = sizeClass->_peak.load( std::memory_order_relaxed );
            while ( peak < live && !sizeClass->_peak.compare_exchange_weak( peak, live, std::memory_order_relaxed ) )
            {
            }
        }
        return static_cast<std::byte*>( block ) + headerBytes;
    }

    void CommandMemory::Release( void* block, const size_t bytes ) noexcept
    {
        if ( block == nullptr )
        {
            return;
        }

        Pool& pool = GetPool();
        const auto [index, footprint] = Classify( bytes );
        void* base = static_cast<std::byte*>( block ) - headerBytes;
        if constexpr ( headerBytes != 0u )
        {
            auto* header = static_cast<DebugHeader*>( base );
            if ( !DIVIDE_ASSERT( header->_live && header->_requestedBytes == bytes,
                                "Invalid command memory release" ) )
            {
                return;
            }
            header->_live = false;
        }
        pool._liveBytes.fetch_sub( footprint, std::memory_order_relaxed );
        if ( index < classCount )
        {
            SizeClass& sizeClass = pool._classes[index];
            sizeClass._live.fetch_sub( 1u, std::memory_order_relaxed );
            if ( ReserveRetainedBytes( pool, footprint ) )
            {
                if ( sizeClass._free.try_enqueue( base ) )
                {
                    return;
                }
                pool._retainedBytes.fetch_sub( footprint, std::memory_order_relaxed );
            }
        }
        ::operator delete( base, alignment );
    }

    void CommandMemory::EndFrame() noexcept
    {
        Pool& pool = GetPool();
        for ( size_t i = 0u; i < classCount; ++i )
        {
            SizeClass& sizeClass = pool._classes[i];
            const size_t live = sizeClass._live.load( std::memory_order_relaxed );
            sizeClass._recentPeaks[pool._historyIndex] = std::max( live, sizeClass._peak.exchange( live, std::memory_order_relaxed ) );
            const size_t peak = *std::max_element( sizeClass._recentPeaks.begin(), sizeClass._recentPeaks.end() );
            const size_t keep = peak;
            const size_t available = sizeClass._free.size_approx();
            if ( available > keep )
            {
                TrimClass( pool, i, std::min( available - keep, MAX_TRIM_BLOCKS_PER_CLASS ) );
            }
        }
        pool._historyIndex = ( pool._historyIndex + 1u ) % TRIM_WINDOW_FRAMES;
    }

    void CommandMemory::Trim() noexcept
    {
        Pool& pool = GetPool();
        for ( size_t i = 0u; i < classCount; ++i )
        {
            TrimClass( pool, i, std::numeric_limits<size_t>::max() );
        }
    }

    CommandMemory::Stats CommandMemory::GetStats() noexcept
    {
        const Pool& pool = GetPool();
        return {
            pool._heapAllocations.load( std::memory_order_relaxed ),
            pool._liveBytes.load( std::memory_order_relaxed ),
            pool._retainedBytes.load( std::memory_order_relaxed )
        };
    }

    void* CommandMemoryAllocator::allocate( const size_t bytes, const int )
    {
        return CommandMemory::Acquire( bytes );
    }

    void* CommandMemoryAllocator::allocate( const size_t bytes, const size_t requestedAlignment, const size_t offset, const int )
    {
        if ( requestedAlignment > Config::CommandMemory::ALIGNMENT || offset != 0u )
        {
            DIVIDE_UNEXPECTED_CALL_MSG( "Unsupported command payload alignment" );
        }
        return CommandMemory::Acquire( bytes );
    }

    void CommandMemoryAllocator::deallocate( void* block, const size_t bytes ) noexcept
    {
        CommandMemory::Release( block, bytes );
    }
}
