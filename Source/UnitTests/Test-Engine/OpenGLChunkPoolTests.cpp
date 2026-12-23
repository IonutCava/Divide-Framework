// Copyright (c) 2026 DIVIDE-Studio

#include "UnitTests/unitTestCommon.h"
#include "Platform/Video/RenderBackend/OpenGL/Buffers/Headers/glChunkPool.h"

namespace Divide
{
    namespace
    {
        // A block is the ID of the chunk it came from.
        struct TestChunk
        {
            [[nodiscard]] bool take( U32& blockOut )
            {
                if ( _room == 0u )
                {
                    return false;
                }
                --_room;
                blockOut = _id;
                return true;
            }

            [[nodiscard]] bool containsBlock( const U32 block ) const { return block == _id; }
            void deallocate( const U32 ) { ++_room; }

            U32 _id{ 0u };
            U32 _room{ 0u };
        };

        using TestPool = GLUtil::GLMemory::ChunkPool<TestChunk, U32>;

        // Bounded, so a lock held for too long fails the test instead of stopping the run.
        [[nodiscard]] bool WaitFor( const std::atomic_bool& flag )
        {
            const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds( 5 );
            while ( !flag )
            {
                if ( std::chrono::steady_clock::now() > deadline )
                {
                    return false;
                }
                std::this_thread::sleep_for( std::chrono::milliseconds( 1 ) );
            }
            return true;
        }

        [[nodiscard]] U32 Allocate( TestPool& pool, const bool isMainThread, const U32 chunkID, const U32 room )
        {
            U32 block = 0u;
            const bool isAllocated = pool.allocate( isMainThread,
                                                    [&block]( TestChunk& chunk ) { return chunk.take( block ); },
                                                    [chunkID, room] { return std::make_unique<TestChunk>( chunkID, room ); } );
            return isAllocated ? block : 0u;
        }
    }

    TEST_CASE( "The main thread uses OpenGL buffer memory while a worker waits for a new chunk", "[renderer][opengl]" )
    {
        TestPool pool;
        const U32 firstBlock = Allocate( pool, true, 1u, 1u );
        REQUIRE( firstBlock == 1u );

        std::atomic_bool isCreating{ false };
        std::atomic_bool isMainDone{ false };
        std::atomic_bool isMainDoneDuringWait{ false };
        bool isWorkerAllocated = false;
        U32 workerBlock = 0u;
        std::thread worker( [&pool, &isCreating, &isMainDone, &isMainDoneDuringWait, &isWorkerAllocated, &workerBlock]
        {
            isWorkerAllocated = pool.allocate( false,
                                               [&workerBlock]( TestChunk& chunk ) { return chunk.take( workerBlock ); },
                                               [&isCreating, &isMainDone, &isMainDoneDuringWait]
                                               {
                                                   // Stands for the wait for the GPU
                                                   isCreating           = true;
                                                   isMainDoneDuringWait = WaitFor( isMainDone );
                                                   return std::make_unique<TestChunk>( 2u, 1u );
                                               } );
        } );

        const bool hasWorkerStarted = WaitFor( isCreating );
        pool.retire( firstBlock, [] { return 1u; } );
        pool.releaseRetired( 1u );
        const U32 reusedBlock = Allocate( pool, true, 3u, 1u );
        const U32 extraBlock  = Allocate( pool, true, 4u, 1u );
        isMainDone = true;
        worker.join();

        CHECK( hasWorkerStarted );
        CHECK( isMainDoneDuringWait );
        CHECK( reusedBlock == 1u );
        CHECK( extraBlock == 4u );
        CHECK( isWorkerAllocated );
        CHECK( workerBlock == 2u );
    }

    TEST_CASE( "Workers that need OpenGL buffer memory at the same time share one new chunk", "[renderer][opengl]" )
    {
        TestPool pool;
        REQUIRE( Allocate( pool, true, 1u, 1u ) == 1u );

        std::atomic_bool isCreating{ false };
        std::atomic_bool hasSecondSearched{ false };
        std::atomic_bool hasSecondSearchedDuringWait{ false };
        std::atomic_uint createdCount{ 0u };
        bool isFirstAllocated  = false;
        bool isSecondAllocated = false;
        U32 firstBlock  = 0u;
        U32 secondBlock = 0u;

        std::thread first( [&pool, &isCreating, &hasSecondSearched, &hasSecondSearchedDuringWait, &createdCount,
                            &isFirstAllocated, &firstBlock]
        {
            isFirstAllocated = pool.allocate( false,
                                              [&firstBlock]( TestChunk& chunk ) { return chunk.take( firstBlock ); },
                                              [&isCreating, &hasSecondSearched, &hasSecondSearchedDuringWait, &createdCount]
                                              {
                                                  isCreating                  = true;
                                                  hasSecondSearchedDuringWait = WaitFor( hasSecondSearched );
                                                  ++createdCount;
                                                  return std::make_unique<TestChunk>( 2u, 2u );
                                              } );
        } );
        const bool hasFirstStarted = WaitFor( isCreating );
        std::thread second( [&pool, &hasSecondSearched, &createdCount, &isSecondAllocated, &secondBlock]
        {
            isSecondAllocated = pool.allocate( false,
                                               [&hasSecondSearched, &secondBlock]( TestChunk& chunk )
                                               {
                                                   const bool hasTaken = chunk.take( secondBlock );
                                                   hasSecondSearched   = true;
                                                   return hasTaken;
                                               },
                                               [&createdCount]
                                               {
                                                   ++createdCount;
                                                   return std::make_unique<TestChunk>( 3u, 1u );
                                               } );
        } );
        first.join();
        second.join();

        CHECK( hasFirstStarted );
        CHECK( hasSecondSearchedDuringWait );
        CHECK( createdCount == 1u );
        CHECK( isFirstAllocated );
        CHECK( isSecondAllocated );
        CHECK( firstBlock == 2u );
        CHECK( secondBlock == 2u );
    }

    TEST_CASE( "An OpenGL chunk pool stays usable after the driver has no memory for a new chunk", "[renderer][opengl]" )
    {
        const bool isMainThread = GENERATE( true, false );

        TestPool pool;
        const U32 firstBlock = Allocate( pool, isMainThread, 1u, 1u );
        REQUIRE( firstBlock == 1u );

        U32 block = 0u;
        const auto allocateWithoutMemory = [&pool, &block, isMainThread]
        {
            return pool.allocate( isMainThread,
                                  [&block]( TestChunk& chunk ) { return chunk.take( block ); },
                                  [] { return std::unique_ptr<TestChunk>{}; } );
        };
        CHECK_FALSE( allocateWithoutMemory() );
        CHECK( block == 0u );

        // A retired block needs no new chunk
        pool.retire( firstBlock, [] { return 1u; } );
        pool.releaseRetired( 1u );
        CHECK( allocateWithoutMemory() );
        CHECK( block == 1u );

        CHECK( Allocate( pool, isMainThread, 2u, 1u ) == 2u );
    }
}
