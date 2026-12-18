#include "Headers/RenderPackageTable.h"

namespace Divide
{
    namespace
    {
        [[nodiscard]] U32 HomeSlot( const RenderStagePass stagePass, const U32 capacity ) noexcept
        {
            const U64 key = to_U64( to_base( stagePass._stage ) ) |
                            to_U64( to_base( stagePass._passType ) ) << 8u |
                            to_U64( stagePass._index ) << 16u |
                            to_U64( to_base( stagePass._variant ) ) << 32u |
                            to_U64( to_base( stagePass._pass ) ) << 40u;

            // Fibonacci hashing: only the top bits of the product depend on every key bit, so the slot comes from those.
            return to_U32( (key * 0x9E3779B97F4A7C15ull) >> (64 - std::countr_zero( capacity )) );
        }
    } // namespace

    RenderPackageTable::Table::Table( const U32 capacity )
        : _slots( std::make_unique<Slot[]>( capacity ) )
        , _capacity( capacity )
    {
    }

    RenderPackageTable::~RenderPackageTable()
    {
        Table* table = _table.load( std::memory_order_acquire );
        if ( table == nullptr )
        {
            return;
        }

        for ( U32 i = 0u; i < table->_capacity; ++i )
        {
            delete table->_slots[i]._package.load( std::memory_order_relaxed );
        }

        delete table;
    }

    RenderPackage* RenderPackageTable::Find( const Table& table, const RenderStagePass stagePass ) noexcept
    {
        const U32 mask = table._capacity - 1u;
        for ( U32 i = HomeSlot( stagePass, table._capacity ), probes = 0u; probes < table._capacity; i = (i + 1u) & mask, ++probes )
        {
            const Slot& slot = table._slots[i];
            RenderPackage* package = slot._package.load( std::memory_order_acquire );
            if ( package == nullptr )
            {
                return nullptr;
            }
            if ( slot._stagePass == stagePass )
            {
                return package;
            }
        }

        return nullptr;
    }

    void RenderPackageTable::Insert( Table& table, const RenderStagePass stagePass, RenderPackage* package ) noexcept
    {
        const U32 mask = table._capacity - 1u;
        for ( U32 i = HomeSlot( stagePass, table._capacity );; i = (i + 1u) & mask )
        {
            Slot& slot = table._slots[i];
            if ( slot._package.load( std::memory_order_relaxed ) == nullptr )
            {
                slot._stagePass = stagePass;
                slot._package.store( package, std::memory_order_release );
                return;
            }
        }
    }

    RenderPackage* RenderPackageTable::find( const RenderStagePass stagePass ) const noexcept
    {
        const Table* table = _table.load( std::memory_order_acquire );
        return table != nullptr ? Find( *table, stagePass ) : nullptr;
    }

    RenderPackage& RenderPackageTable::getOrCreate( const RenderStagePass stagePass, bool* const created )
    {
        if ( created != nullptr )
        {
            *created = false;
        }

        if ( RenderPackage* package = find( stagePass ); package != nullptr ) [[likely]]
        {
            return *package;
        }

        LockGuard<SharedMutex> w_lock( _insertLock );

        Table* table = _table.load( std::memory_order_acquire );
        if ( table != nullptr )
        {
            if ( RenderPackage* package = Find( *table, stagePass ); package != nullptr )
            {
                return *package;
            }
        }

        const U32 size = _size.load( std::memory_order_relaxed ) + 1u;
        // Keep the load factor at or below 3/4 so probe chains stay short and always end at an empty slot.
        if ( table == nullptr || size * 4u > table->_capacity * 3u )
        {
            auto grown = std::make_unique<Table>( table == nullptr ? INITIAL_CAPACITY : table->_capacity * 2u );
            if ( table != nullptr )
            {
                for ( U32 i = 0u; i < table->_capacity; ++i )
                {
                    const Slot& slot = table->_slots[i];
                    if ( RenderPackage* package = slot._package.load( std::memory_order_relaxed ); package != nullptr )
                    {
                        Insert( *grown, slot._stagePass, package );
                    }
                }
                grown->_retired.reset( table );
            }

            table = grown.release();
            _table.store( table, std::memory_order_release );
        }

        auto package = std::make_unique<RenderPackage>();
        RenderPackage& ret = *package;
        Insert( *table, stagePass, package.release() );
        _size.store( size, std::memory_order_relaxed );
        if ( created != nullptr )
        {
            *created = true;
        }

        return ret;
    }

    size_t RenderPackageTable::size() const noexcept
    {
        return _size.load( std::memory_order_relaxed );
    }

    size_t RenderPackageTable::capacity() const noexcept
    {
        const Table* table = _table.load( std::memory_order_acquire );
        return table != nullptr ? table->_capacity : 0u;
    }

} // namespace Divide
