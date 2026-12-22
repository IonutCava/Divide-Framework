// Copyright (c) 2026 DIVIDE-Studio

#pragma once
#ifndef DVD_SCENE_GRAPH_COLLISION_BROADPHASE_H_
#define DVD_SCENE_GRAPH_COLLISION_BROADPHASE_H_

#include "Core/Math/BoundingVolumes/Headers/BoundingBox.h"
#include "Core/Math/BoundingVolumes/Headers/BoundingSphere.h"

namespace Divide
{
    /// Contiguous broadphase over active collidable rigid-body nodes.
    /// Concurrent queries share a read lock while lifecycle mutations take an exclusive lock.
    template <typename BoundsT>
    class SceneGraphCollisionBroadphase final : NonCopyable
    {
    public:
        struct Entry
        {
            I64 _guid = -1;
            BoundsT* _bounds = nullptr;
            bool _isStatic = false;
            /// Someone handles this node's collisions; pairs without a listener are never reported
            bool _hasListener = false;
        };

        void registerOrUpdate( const I64 guid, BoundsT* bounds, const bool isStatic, const bool hasListener )
        {
            DIVIDE_ASSERT( bounds != nullptr );
            LockGuard<SharedMutex> w_lock( _lock );
            const auto it = _guidToIndex.find( guid );
            if ( it != _guidToIndex.end() )
            {
                Entry& entry = _entries[it->second];
                entry._bounds = bounds;
                entry._isStatic = isStatic;
                setListener( entry, hasListener );
                return;
            }

            const size_t index = _entries.size();
            _entries.push_back( Entry{ guid, bounds, isStatic } );
            setListener( _entries.back(), hasListener );
            _guidToIndex.emplace( guid, index );
        }

        void updateStaticState( const I64 guid, const bool isStatic )
        {
            LockGuard<SharedMutex> w_lock( _lock );
            const auto it = _guidToIndex.find( guid );
            if ( it != _guidToIndex.end() )
            {
                _entries[it->second]._isStatic = isStatic;
            }
        }

        void updateListener( const I64 guid, const bool hasListener )
        {
            LockGuard<SharedMutex> w_lock( _lock );
            const auto it = _guidToIndex.find( guid );
            if ( it != _guidToIndex.end() )
            {
                setListener( _entries[it->second], hasListener );
            }
        }

        void unregister( const I64 guid )
        {
            LockGuard<SharedMutex> w_lock( _lock );
            const auto it = _guidToIndex.find( guid );
            if ( it == _guidToIndex.end() )
            {
                return;
            }

            const size_t index = it->second;
            const size_t lastIndex = _entries.size() - 1u;
            setListener( _entries[index], false );
            _guidToIndex.erase( it );
            if ( index != lastIndex )
            {
                const Entry moved = _entries[lastIndex];
                _entries[index] = moved;
                _guidToIndex[moved._guid] = index;
            }
            _entries.pop_back();
        }

        void clear()
        {
            LockGuard<SharedMutex> w_lock( _lock );
            _entries.clear();
            _guidToIndex.clear();
            _listenerCount.store( 0u, std::memory_order_relaxed );
        }

        [[nodiscard]] size_t size() const noexcept
        {
            SharedLock<SharedMutex> r_lock( _lock );
            return _entries.size();
        }

        [[nodiscard]] bool contains( const I64 guid ) const
        {
            SharedLock<SharedMutex> r_lock( _lock );
            return _guidToIndex.find( guid ) != _guidToIndex.end();
        }

        /// Without listeners no query can report a pair, so callers can skip the walk without taking the lock
        [[nodiscard]] bool hasListeners() const noexcept
        {
            return _listenerCount.load( std::memory_order_relaxed ) > 0u;
        }

        /// Tests a querying collidable rigid body against all other active collidable rigid bodies.
        /// Only considers pairs in which at least one side has a collision listener.
        /// Appends hit bounds pointers to hitsOut and returns the number of candidate nodes bounds-tested.
        template <typename HitContainer>
        [[nodiscard]] U32 query( const I64 queryGuid,
                                 const BoundingSphere& querySphere,
                                 const BoundingBox& queryBox,
                                 const bool queryIsStatic,
                                 const bool queryHasListener,
                                 HitContainer& hitsOut ) const
        {
            U32 visited = 0u;
            SharedLock<SharedMutex> r_lock( _lock );
            const size_t count = _entries.size();
            const Entry* const entries = _entries.data();
            for ( size_t i = 0u; i < count; ++i )
            {
                const Entry& entry = entries[i];
                if ( entry._guid == queryGuid ||
                     (queryIsStatic && entry._isStatic) ||
                     (!queryHasListener && !entry._hasListener) )
                {
                    continue;
                }

                ++visited;
                if ( entry._bounds->getBoundingSphere().collision( querySphere ) &&
                     entry._bounds->getBoundingBox().collision( queryBox ) )
                {
                    hitsOut.push_back( entry._bounds );
                }
            }
            return visited;
        }

    private:
        /// Requires the exclusive lock
        void setListener( Entry& entry, const bool hasListener ) noexcept
        {
            if ( entry._hasListener == hasListener )
            {
                return;
            }

            entry._hasListener = hasListener;
            if ( hasListener )
            {
                _listenerCount.fetch_add( 1u, std::memory_order_relaxed );
            }
            else
            {
                _listenerCount.fetch_sub( 1u, std::memory_order_relaxed );
            }
        }

    private:
        mutable SharedMutex _lock;
        vector<Entry> _entries;
        hashMap<I64, size_t> _guidToIndex;
        std::atomic<size_t> _listenerCount{ 0u };
    };
} // namespace Divide

#endif //DVD_SCENE_GRAPH_COLLISION_BROADPHASE_H_
