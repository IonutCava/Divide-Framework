// Copyright (c) 2026 DIVIDE-Studio

#pragma once

#include "Core/Headers/TaskPool.h"

namespace Divide
{
    struct ParallelSortDescriptor
    {
        /// Sequences shorter than this sort on the calling thread.
        U32 _parallelThreshold{ U32_MAX };
        /// Smallest run a partition sorts before the merge passes.
        U32 _minPartitionSize{ Config::PARALLEL_SORT_MIN_PARTITION_SIZE };
        TaskPriority _priority{ TaskPriority::DONT_CARE };
    };

    /// Stable sort of [data, data + count) that uses scratch[0, count) as its merge buffer.
    /// Both buffers belong to the caller, so a call allocates nothing. Equal elements keep their input order,
    /// which makes the result independent of the worker count and of the serial/parallel threshold.
    template<typename T, typename Compare>
    void ParallelStableSort( TaskPool& pool, T* const data, const size_t count, T* const scratch, const ParallelSortDescriptor& descriptor, const Compare& compare )
    {
        if ( count < 2u )
        {
            return;
        }

        const size_t minPartitionSize = std::max( size_t{ descriptor._minPartitionSize }, size_t{ 2u } );
        const size_t partitionCount = std::min( pool.threads().size() + 1u, count / minPartitionSize );
        if ( count < descriptor._parallelThreshold || partitionCount < 2u )
        {
            eastl::merge_sort_buffer( data, data + count, scratch, compare );
            return;
        }

        const size_t runSize = (count + partitionCount - 1u) / partitionCount;
        ParallelForDescriptor forDescriptor{};
        forDescriptor._iterCount = to_U32( partitionCount );
        forDescriptor._partitionSize = 1u;
        forDescriptor._priority = descriptor._priority;
        Parallel_For( pool, forDescriptor, [&]( const U32 start, const U32 end )
        {
            for ( size_t run = start; run < end; ++run )
            {
                const size_t first = std::min( run * runSize, count );
                const size_t last = std::min( first + runSize, count );
                eastl::merge_sort_buffer( data + first, data + last, scratch + first, compare );
            }
        } );

        T* source = data;
        T* target = scratch;
        for ( size_t width = runSize; width < count; width *= 2u )
        {
            const size_t pairSize = 2u * width;
            forDescriptor._iterCount = to_U32( (count + pairSize - 1u) / pairSize );
            Parallel_For( pool, forDescriptor, [&]( const U32 start, const U32 end )
            {
                for ( size_t pair = start; pair < end; ++pair )
                {
                    const size_t first = pair * pairSize;
                    const size_t middle = std::min( first + width, count );
                    const size_t last = std::min( first + pairSize, count );
                    eastl::merge( source + first, source + middle, source + middle, source + last, target + first, compare );
                }
            } );
            std::swap( source, target );
        }

        if ( source != data )
        {
            eastl::copy( source, source + count, data );
        }
    }
} //namespace Divide
