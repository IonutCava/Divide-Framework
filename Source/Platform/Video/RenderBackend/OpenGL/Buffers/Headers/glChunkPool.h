// Copyright (c) 2026 DIVIDE-Studio

#pragma once
#ifndef DVD_GL_CHUNK_POOL_H_
#define DVD_GL_CHUNK_POOL_H_

#include "glRetiredBlocks.h"

namespace Divide::GLUtil::GLMemory
{
    /// Owns the chunks of one allocator and the freed blocks that wait for the GPU. A worker waits for the GPU when it
    /// makes a chunk, so that never happens under the lock that the main thread takes every frame.
    template<typename ChunkType, typename BlockType>
    class ChunkPool final : NonCopyable, NonMovable
    {
    public:
        /// `take( chunk )` returns true once it got its block from the chunk. `create()` returns a new chunk that has
        /// room for the block, or null if there is no memory for one. Returns false in that case.
        template<typename Take, typename Create>
        [[nodiscard]] bool allocate( const bool isMainThread, Take&& take, Create&& create )
        {
            if ( takeFromChunks( take ) )
            {
                return true;
            }

            UniqueLock<Mutex> creationLock( _creationLock, std::defer_lock );
            if ( !isMainThread )
            {
                // Another worker may have added a chunk while this one waited for its turn
                creationLock.lock();
                if ( takeFromChunks( take ) )
                {
                    return true;
                }
            }

            // The main thread never waits for a worker here. In the rare case that both need memory at once, both make
            // a chunk and later buffers fill the extra one.
            std::unique_ptr<ChunkType> chunk = create();
            if ( chunk == nullptr ) [[unlikely]]
            {
                return false;
            }
            // Nobody else can see the chunk yet, so the block it was made for is still free
            DIVIDE_EXPECTED_CALL( take( *chunk ) );

            LockGuard<Mutex> w_lock( _lock );
            _chunks.push_back( MOV( chunk ) );
            return true;
        }

        /// `nextFence()` returns the number of the next end-frame fence. It runs under the lock, so blocks retire in
        /// fence order.
        template<typename NextFence>
        void retire( const BlockType& block, NextFence&& nextFence )
        {
            LockGuard<Mutex> w_lock( _lock );
            DIVIDE_GPU_ASSERT( !_chunks.empty(), "ChunkPool::retire error: the block outlived its memory" );
            _retiredBlocks.retire( block, nextFence() );
        }

        /// Gives the blocks that waited for `completedFence` or an earlier one back to their chunks
        void releaseRetired( const U64 completedFence )
        {
            LockGuard<Mutex> w_lock( _lock );
            _retiredBlocks.releaseCompleted( completedFence, [this]( const BlockType& block )
            {
                bool found = false;
                for ( const std::unique_ptr<ChunkType>& chunk : _chunks )
                {
                    if ( chunk->containsBlock( block ) )
                    {
                        chunk->deallocate( block );
                        found = true;
                        break;
                    }
                }
                DIVIDE_GPU_ASSERT( found, "ChunkPool::releaseRetired error: unable to release the block" );
            } );
        }

        void reserveRetired( const size_t count )
        {
            LockGuard<Mutex> w_lock( _lock );
            _retiredBlocks.reserve( count );
        }

        /// Destroys every chunk. Waits for a worker that is still making one, so call it only during startup and
        /// shutdown.
        void clear()
        {
            LockGuard<Mutex> creationLock( _creationLock );
            LockGuard<Mutex> w_lock( _lock );
            _retiredBlocks.clear();
            _chunks.clear();
        }

    private:
        template<typename Take>
        [[nodiscard]] bool takeFromChunks( Take&& take )
        {
            LockGuard<Mutex> w_lock( _lock );
            for ( const std::unique_ptr<ChunkType>& chunk : _chunks )
            {
                if ( take( *chunk ) )
                {
                    return true;
                }
            }
            return false;
        }

    private:
        /// Workers hold it while they make a chunk, so only one of them does at a time. Always taken before _lock.
        Mutex _creationLock;
        /// Guards _chunks and _retiredBlocks. Never held during a wait for the GPU.
        Mutex _lock;
        vector<std::unique_ptr<ChunkType>> _chunks;
        RetiredBlocks<BlockType> _retiredBlocks;
    };
}

#endif //DVD_GL_CHUNK_POOL_H_
