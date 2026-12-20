// Copyright (c) 2026 DIVIDE-Studio
#pragma once
#ifndef DVD_DECAL_SPAWN_QUEUE_H_
#define DVD_DECAL_SPAWN_QUEUE_H_

#include "DecalStore.h"

namespace Divide::Decals
{
    /// A sheared owner cannot be represented by an oriented box. Keep the transformed tangent plane,
    /// orthogonalise its second tangent and project the depth onto the resulting normal.
    [[nodiscard]] inline bool ResolveAttachmentAxes( float3 x, float3 y, float3 z, Placement& worldInOut ) noexcept
    {
        const F32 width = x.length();
        if ( !( width > 0.f ) )
        {
            return false;
        }
        x /= width;
        y -= x * Dot( x, y );
        const F32 height = y.length();
        if ( !( height > 0.f ) )
        {
            return false;
        }
        y /= height;
        z -= x * Dot( x, z ) + y * Dot( y, z );
        const F32 depth = z.length();
        if ( !( depth > 0.f ) )
        {
            return false;
        }
        worldInOut._axisX = x;
        worldInOut._axisY = y;
        worldInOut._axisZ = z / depth;
        worldInOut._size  = worldInOut._size * float3{ width, height, depth };
        return true;
    }

    /// One single-writer lane per requester. Keys are assigned by the caller, never by the scheduler.
    class SpawnQueue final
    {
        struct Request
        {
            Placement _local{};
            I64       _owner{ -1 };
        };

        struct Lane
        {
            std::array<Request, Config::Decals::MAX_SPAWNS_PER_REQUESTER> _requests{};
            U32 _count{ 0u };
        };

    public:
        [[nodiscard]] bool push( const U32 key, const Placement& placement, const I64 owner ) noexcept
        {
            if ( key >= _lanes.size() )
            {
                return false;
            }
            Lane& lane = _lanes[key];
            if ( lane._count == lane._requests.size() )
            {
                return false;
            }
            lane._requests[lane._count++] = { placement, owner };
            return true;
        }

        template<typename Resolve>
        void apply( DecalStore& storeInOut, const U32 gameTimeMS, const Resolve& resolve )
        {
            // Expiry ran before the step. Forget stale owners before any free slot can be reused.
            for ( U32 i = 0u; i < _attachedCount; )
            {
                const U32 index = _attached[i];
                const U32 slot  = DecalStore::AUTHORED_SLOT_COUNT + index;
                const Request& request = _owners[index];
                Placement world = request._local;
                if ( storeInOut.isLive( slot ) )
                {
                    if ( resolve( request._owner, world ) && storeInOut.update( slot, world ) )
                    {
                        ++i;
                        continue;
                    }
                    const auto removed = storeInOut.remove( slot );
                    DIVIDE_UNUSED( removed );
                }
                detach( i );
            }

            for ( Lane& lane : _lanes )
            {
                for ( U32 i = 0u; i < lane._count; ++i )
                {
                    const Request& request = lane._requests[i];
                    Placement world = request._local;
                    if ( request._owner != -1 && !resolve( request._owner, world ) )
                    {
                        continue;
                    }
                    const U32 slot = storeInOut.addTransient( world, gameTimeMS );
                    if ( slot == INVALID_SLOT )
                    {
                        continue;
                    }

                    const U32 index = slot - DecalStore::AUTHORED_SLOT_COUNT;
                    if ( _owners[index]._owner != -1 )
                    {
                        detach( _positions[index] );
                    }
                    if ( request._owner != -1 )
                    {
                        _owners[index]              = request;
                        _positions[index]           = _attachedCount;
                        _attached[_attachedCount++] = index;
                    }
                }
                lane._count = 0u;
            }
        }

        void clear() noexcept
        {
            for ( Lane& lane : _lanes )
            {
                lane._count = 0u;
            }
            while ( _attachedCount > 0u )
            {
                detach( _attachedCount - 1u );
            }
        }

    private:
        void detach( const U32 position ) noexcept
        {
            _owners[_attached[position]]._owner = -1;
            const U32 last = _attached[--_attachedCount];
            _attached[position] = last;
            _positions[last]    = position;
        }

        std::array<Lane, Config::Decals::MAX_SPAWN_REQUESTERS> _lanes{};
        std::array<Request, Config::Decals::MAX_TRANSIENT_DECALS> _owners{};
        std::array<U32, Config::Decals::MAX_TRANSIENT_DECALS> _attached{};
        std::array<U32, Config::Decals::MAX_TRANSIENT_DECALS> _positions{};
        U32 _attachedCount{ 0u };
    };
} // namespace Divide::Decals

#endif //DVD_DECAL_SPAWN_QUEUE_H_
