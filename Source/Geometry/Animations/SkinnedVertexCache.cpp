// Copyright (c) 2026 DIVIDE-Studio

#include "Headers/SkinnedVertexCache.h"

namespace Divide::Animation
{
    namespace
    {
        constexpr size_t INITIAL_BUCKET_COUNT = 256u;
    } // namespace

    void SkinnedVertexCache::reset( const U32 capacity )
    {
        _entries.clear();
        _freeEntries.clear();
        _unplacedEntries.clear();
        _buckets.assign( INITIAL_BUCKET_COUNT, NONE );
        _freeRanges.clear();
        if ( capacity > 0u )
        {
            _freeRanges.push_back( { 0u, capacity } );
        }
        _demand   = 0u;
        _capacity = capacity;
        _oldest   = NONE;
        _newest   = NONE;
    }

    void SkinnedVertexCache::beginFrame()
    {
        for ( const U32 index : _unplacedEntries )
        {
            removeEntry( index );
        }
        _unplacedEntries.clear();
        ++_frame;
        _demand = 0u;
    }

    SkinnedVertexCache::Block SkinnedVertexCache::acquire( const PoseKey& pose, const U64 meshID, const U32 vertexCount )
    {
        DIVIDE_ASSERT( pose.valid() && vertexCount > 0u );

        U32 index = findEntry( pose, meshID );
        if ( index != NONE )
        {
            if ( _entries[index]._frame != _frame )
            {
                _demand += vertexCount;
                touch( index );
            }
            return { _entries[index]._base, false };
        }

        _demand += vertexCount;
        index = addEntry( pose, meshID, vertexCount );

        const U32 base        = allocate( vertexCount );
        _entries[index]._base = base;
        if ( base == INVALID_BASE )
        {
            // Kept until the next frame, so that others in the same pose get the same answer and count only once towards the demand
            _unplacedEntries.push_back( index );
        }
        return { base, base != INVALID_BASE };
    }

    U32 SkinnedVertexCache::find( const PoseKey& pose, const U64 meshID ) noexcept
    {
        const U32 index = pose.valid() ? findEntry( pose, meshID ) : NONE;
        if ( index == NONE || _entries[index]._base == INVALID_BASE )
        {
            return INVALID_BASE;
        }
        touch( index );
        return _entries[index]._base;
    }

    U32 SkinnedVertexCache::allocate( const U32 vertexCount )
    {
        if ( vertexCount > _capacity )
        {
            return INVALID_BASE;
        }

        while ( true )
        {
            for ( auto it = _freeRanges.begin(); it != _freeRanges.end(); ++it )
            {
                if ( it->_count >= vertexCount )
                {
                    const U32 base = it->_base;
                    it->_base  += vertexCount;
                    it->_count -= vertexCount;
                    if ( it->_count == 0u )
                    {
                        _freeRanges.erase( it );
                    }
                    return base;
                }
            }

            if ( _oldest == NONE || _entries[_oldest]._frame == _frame )
            {
                return INVALID_BASE;
            }
            removeEntry( _oldest );
        }
    }

    void SkinnedVertexCache::release( const Range range )
    {
        const auto next = std::ranges::lower_bound( _freeRanges, range._base, {}, &Range::_base );
        const bool joinsNext     = next != _freeRanges.end() && range._base + range._count == next->_base;
        const bool joinsPrevious = next != _freeRanges.begin() && std::prev( next )->_base + std::prev( next )->_count == range._base;

        if ( joinsPrevious )
        {
            std::prev( next )->_count += range._count + (joinsNext ? next->_count : 0u);
            if ( joinsNext )
            {
                _freeRanges.erase( next );
            }
        }
        else if ( joinsNext )
        {
            next->_base   = range._base;
            next->_count += range._count;
        }
        else
        {
            _freeRanges.insert( next, range );
        }
    }

    size_t SkinnedVertexCache::bucketOf( const PoseKey& pose, const U64 meshID ) const noexcept
    {
        size_t hash = 17u;
        Util::Hash_combine( hash, pose._source, pose._pose, meshID );
        return hash & (_buckets.size() - 1u);
    }

    U32 SkinnedVertexCache::findEntry( const PoseKey& pose, const U64 meshID ) const noexcept
    {
        if ( _buckets.empty() )
        {
            return NONE;
        }

        U32 index = _buckets[bucketOf( pose, meshID )];
        while ( index != NONE && !(_entries[index]._pose == pose && _entries[index]._meshID == meshID) )
        {
            index = _entries[index]._nextInBucket;
        }
        return index;
    }

    U32 SkinnedVertexCache::addEntry( const PoseKey& pose, const U64 meshID, const U32 vertexCount )
    {
        if ( entryCount() >= _buckets.size() )
        {
            growBuckets();
        }

        U32 index = to_U32( _entries.size() );
        if ( _freeEntries.empty() )
        {
            _entries.emplace_back();
        }
        else
        {
            index = _freeEntries.back();
            _freeEntries.pop_back();
        }

        U32& bucket     = _buckets[bucketOf( pose, meshID )];
        _entries[index] =
        {
            ._pose         = pose,
            ._meshID       = meshID,
            ._frame        = _frame,
            ._vertexCount  = vertexCount,
            ._nextInBucket = bucket
        };
        bucket = index;
        linkNewest( index );
        return index;
    }

    void SkinnedVertexCache::removeEntry( const U32 index )
    {
        const Entry& entry = _entries[index];

        U32* link = &_buckets[bucketOf( entry._pose, entry._meshID )];
        while ( *link != index )
        {
            link = &_entries[*link]._nextInBucket;
        }
        *link = entry._nextInBucket;

        unlink( index );
        if ( entry._base != INVALID_BASE )
        {
            release( { entry._base, entry._vertexCount } );
        }
        _freeEntries.push_back( index );
    }

    void SkinnedVertexCache::growBuckets()
    {
        _buckets.assign( std::max( INITIAL_BUCKET_COUNT, _buckets.size() * 2u ), NONE );
        for ( U32 index = _oldest; index != NONE; index = _entries[index]._newer )
        {
            Entry& entry        = _entries[index];
            U32& bucket         = _buckets[bucketOf( entry._pose, entry._meshID )];
            entry._nextInBucket = std::exchange( bucket, index );
        }
    }

    void SkinnedVertexCache::unlink( const U32 index ) noexcept
    {
        const Entry& entry = _entries[index];
        (entry._older != NONE ? _entries[entry._older]._newer : _oldest) = entry._newer;
        (entry._newer != NONE ? _entries[entry._newer]._older : _newest) = entry._older;
    }

    void SkinnedVertexCache::linkNewest( const U32 index ) noexcept
    {
        Entry& entry = _entries[index];
        entry._older = _newest;
        entry._newer = NONE;
        (_newest != NONE ? _entries[_newest]._newer : _oldest) = index;
        _newest = index;
    }

    void SkinnedVertexCache::touch( const U32 index ) noexcept
    {
        if ( _entries[index]._frame != _frame )
        {
            _entries[index]._frame = _frame;
            unlink( index );
            linkNewest( index );
        }
    }

} // namespace Divide::Animation
