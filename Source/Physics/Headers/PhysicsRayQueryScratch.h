// Copyright (c) 2026 DIVIDE-Studio
#pragma once
#ifndef DVD_PHYSICS_RAY_QUERY_SCRATCH_H_
#define DVD_PHYSICS_RAY_QUERY_SCRATCH_H_

#include <memory>

namespace Divide
{
    class PhysicsAPIWrapper;

    /// Backend-defined temporary buffers for ray queries. Derived types hold engine containers only.
    struct PhysicsRayQueryStorage
    {
        virtual ~PhysicsRayQueryStorage() = default;
    };

    /// Caller-owned temporary storage for PhysicsAPIWrapper::intersect, kept next to the retained result vector.
    /// Queries clear it but keep its capacity. Concurrent or nested queries need separate instances.
    class PhysicsRayQueryScratch
    {
        friend class PhysicsAPIWrapper;

        std::unique_ptr<PhysicsRayQueryStorage> _storage;
        /// Identifies the storage type held in _storage, so a different backend replaces it
        const void* _storageType = nullptr;
    };
}

#endif //DVD_PHYSICS_RAY_QUERY_SCRATCH_H_
