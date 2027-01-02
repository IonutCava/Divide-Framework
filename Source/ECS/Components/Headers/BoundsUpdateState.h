// Copyright (c) 2026 DIVIDE-Studio

#pragma once

#include "Core/Math/BoundingVolumes/Headers/BoundingBox.h"
#include "Core/Math/BoundingVolumes/Headers/BoundingSphere.h"
#include "Core/Math/BoundingVolumes/Headers/OBB.h"

#include <atomic>

namespace Divide
{
    template<typename Node, typename GetParent, typename Mark>
    void MarkAncestorBoundsChanged(Node* node, const GetParent& getParent, const Mark& mark)
    {
        while (node != nullptr)
        {
            mark(*node);
            node = getParent(*node);
        }
    }

    /// Rebuilds a stale node from its own bounds and its direct children, stale descendants first. Current subtrees are
    /// read but not walked. Every ancestor of a stale node must be stale too.
    template<typename Node, typename TakeStale, typename Reset, typename ForEachChild, typename Add>
    void RefreshStaleBounds( Node& node, const TakeStale& takeStale, const Reset& reset, const ForEachChild& forEachChild, const Add& add )
    {
        if ( !takeStale( node ) )
        {
            return;
        }

        reset( node );
        forEachChild( node, [&]( Node& child )
        {
            RefreshStaleBounds( child, takeStale, reset, forEachChild, add );
            add( node, child );
        } );
    }

    template<typename Sphere>
    [[nodiscard]] bool BoundingSphereChanged(const Sphere& previous, const Sphere& current) noexcept
    {
        const auto& a = previous._sphere;
        const auto& b = current._sphere;
        return a.x != b.x || a.y != b.y || a.z != b.z || a.w != b.w;
    }

    [[nodiscard]] inline OBB CalculateBoundsOBB(const BoundingBox& worldBounds, const BoundingBox& referenceBounds,
                                                 const bool containsWorldSpaceBounds, const mat4<F32>& worldMatrix)
    {
        OBB result{};
        if (containsWorldSpaceBounds)
        {
            result.fromBoundingBox(worldBounds);
        }
        else
        {
            result.fromBoundingBox(referenceBounds, worldMatrix);
        }
        return result;
    }

    // Recomputes lazily, never eagerly: building an OBB asserts on sheared world matrices that most nodes never need an OBB for.
    class BoundsOBBCache
    {
    public:
        void invalidate() noexcept
        {
            _dirty.store(true, std::memory_order_release);
        }

        template<typename Compute>
        [[nodiscard]] OBB get(const Compute& compute)
        {
            LockGuard<Mutex> lock(_lock);
            if (_dirty.exchange(false, std::memory_order_acq_rel))
            {
                _obb = compute();
            }
            return _obb;
        }

    private:
        Mutex _lock;
        std::atomic_bool _dirty{true};
        OBB _obb{};
    };

    /// Holds the sphere a node had before its bounds changed, until someone reports the change
    class PreviousBounds
    {
    public:
        /// Keeps the oldest sphere if the bounds change again before take(), because that is where the node was last reported
        void record( const BoundingSphere& previous ) noexcept
        {
            if ( !_isPending )
            {
                _sphere    = previous;
                _isPending = true;
            }
        }

        [[nodiscard]] std::optional<BoundingSphere> take() noexcept
        {
            if ( !std::exchange( _isPending, false ) )
            {
                return std::nullopt;
            }

            return _sphere;
        }

    private:
        BoundingSphere _sphere{};
        bool           _isPending = false;
    };

    class BoundsChangeCounter
    {
    public:
        void markChanged() noexcept
        {
            _revision.fetch_add(1u, std::memory_order_release);
        }

        [[nodiscard]] U64 revision() const noexcept
        {
            return _revision.load(std::memory_order_acquire);
        }

    private:
        std::atomic<U64> _revision{0u};
    };

    class BoundsChangeTracker
    {
    public:
        [[nodiscard]] bool changed(const U64 revision) const noexcept
        {
            return _applied != revision;
        }

        void capture(const U64 revision) noexcept
        {
            _captured = revision;
        }

        [[nodiscard]] bool capturedChanged() const noexcept
        {
            return changed(_captured);
        }

        void complete() noexcept
        {
            _applied = _captured;
        }

    private:
        U64 _applied = U64_MAX;
        U64 _captured = U64_MAX;
    };

    class BoundsUpdateState
    {
    public:
        void markDirty(const U32 mask) noexcept
        {
            _dirtyMask.fetch_or(mask);
        }

        [[nodiscard]] bool dirty() const noexcept
        {
            return _dirtyMask.load() != 0u;
        }

        [[nodiscard]] bool consumeDirty() noexcept
        {
            _recomputed = _dirtyMask.exchange(0u) != 0u;
            return _recomputed;
        }

        [[nodiscard]] bool recomputed() const noexcept { return _recomputed; }

        void update(BoundingBox& bounds, const BoundingBox& reference,
                    const bool worldSpace, const mat4<F32>& worldMatrix) const noexcept
        {
            if (worldSpace)
            {
                bounds.set(reference);
            }
            else
            {
                bounds.transform(reference, worldMatrix);
            }
        }

    private:
        std::atomic_uint _dirtyMask{0u};
        bool _recomputed = false;
    };

    enum class BoundsSpace : U8
    {
        LOCAL = 0u,
        WORLD = 1u
    };

    /// A box that replaces a node's own bounds for one instance: in world space for geometry that the node's transform does
    /// not place, in local space for a shape that differs per instance, such as an animated pose.
    /// The owner sets it outside the bounds update; the bounds system applies it at its next update.
    class BoundsOverride
    {
    public:
        void set( const BoundingBox& bounds, const BoundsSpace space ) noexcept
        {
            _bounds.set( bounds );
            _space = space;
            ++_revision;
        }

        [[nodiscard]] bool pending() const noexcept { return _revision != _appliedRevision; }
        [[nodiscard]] bool active() const noexcept { return _appliedRevision != 0u; }
        /// The space of the last applied box
        [[nodiscard]] BoundsSpace space() const noexcept { return _appliedSpace; }

        /// Applies any pending box. Once one has been applied, it replaces the node's own bounds.
        [[nodiscard]] const BoundingBox& apply(const BoundingBox& nodeBounds) noexcept
        {
            _appliedRevision = _revision;
            _appliedSpace    = _space;
            return active() ? _bounds : nodeBounds;
        }

    private:
        BoundingBox _bounds{};
        U32 _revision = 0u;
        U32 _appliedRevision = 0u;
        BoundsSpace _space = BoundsSpace::LOCAL;
        BoundsSpace _appliedSpace = BoundsSpace::LOCAL;
    };
}
