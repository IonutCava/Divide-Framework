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
        };

        void registerOrUpdate( const I64 guid, BoundsT* bounds, const bool isStatic )
        {
            DIVIDE_ASSERT( bounds != nullptr );
            LockGuard<SharedMutex> w_lock( _lock );
            const auto it = _guidToIndex.find( guid );
            if ( it != _guidToIndex.end() )
            {
                Entry& entry = _entries[it->second];
                entry._bounds = bounds;
                entry._isStatic = isStatic;
                return;
            }

            const size_t index = _entries.size();
            _entries.push_back( Entry{ guid, bounds, isStatic } );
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

        /// Tests a querying collidable rigid body against all other active collidable rigid bodies.
        /// Appends hit bounds pointers to hitsOut and returns the number of candidate nodes bounds-tested.
        template <typename HitContainer>
        [[nodiscard]] U32 query( const I64 queryGuid,
                                 const BoundingSphere& querySphere,
                                 const BoundingBox& queryBox,
                                 const bool queryIsStatic,
                                 HitContainer& hitsOut ) const
        {
            U32 visited = 0u;
            SharedLock<SharedMutex> r_lock( _lock );
            const size_t count = _entries.size();
            const Entry* const entries = _entries.data();
            for ( size_t i = 0u; i < count; ++i )
            {
                const Entry& entry = entries[i];
                if ( entry._guid == queryGuid || (queryIsStatic && entry._isStatic) )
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
        mutable SharedMutex _lock;
        vector<Entry> _entries;
        hashMap<I64, size_t> _guidToIndex;
    };
} // namespace Divide

#endif //DVD_SCENE_GRAPH_COLLISION_BROADPHASE_H_
