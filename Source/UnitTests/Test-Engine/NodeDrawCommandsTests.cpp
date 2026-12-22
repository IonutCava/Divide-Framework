// Copyright (c) 2026 DIVIDE-Studio

#include "UnitTests/unitTestCommon.h"
#include "Platform/Video/Headers/NodeDrawCommands.h"

namespace Divide
{
    namespace
    {
        void AddCommands( GenericDrawCommandContainer& commandsOut, const U32 count )
        {
            for ( U32 i = 0u; i < count; ++i )
            {
                commandsOut.emplace_back()._cmd.indexCount = i + 1u;
            }
        }
    } // namespace

    TEST_CASE( "Node draw commands are built once", "[renderer][node_draw_commands]" )
    {
        NodeDrawCommands drawCommands;
        CHECK( drawCommands.commands().empty() );

        // A node that isn't ready adds nothing, so the next pass has to try again
        CHECK_FALSE( drawCommands.buildOnce( []( GenericDrawCommandContainer& ) {} ) );
        CHECK( drawCommands.commands().empty() );

        CHECK( drawCommands.buildOnce( []( GenericDrawCommandContainer& commandsOut ) { AddCommands( commandsOut, 2u ); } ) );
        REQUIRE( drawCommands.commands().size() == 2u );
        CHECK( drawCommands.commands()[1]._cmd.indexCount == 2u );

        bool builtAgain = false;
        CHECK( drawCommands.buildOnce( [&builtAgain]( GenericDrawCommandContainer& ) { builtAgain = true; } ) );
        CHECK_FALSE( builtAgain );
    }

    TEST_CASE( "Copies of node draw commands carry the current render options", "[renderer][node_draw_commands]" )
    {
        NodeDrawCommands drawCommands;
        REQUIRE( drawCommands.buildOnce( []( GenericDrawCommandContainer& commandsOut )
        {
            AddCommands( commandsOut, 2u );
            enableOption( commandsOut.front(), CmdRenderOptions::RENDER_INDIRECT );
        } ) );

        GenericDrawCommandContainer copy;
        AddCommands( copy, 5u );

        drawCommands.setRenderOptions( false, true );
        drawCommands.copyTo( copy );
        REQUIRE( copy.size() == 2u );
        for ( const GenericDrawCommand& command : copy )
        {
            CHECK_FALSE( isEnabledOption( command, CmdRenderOptions::RENDER_GEOMETRY ) );
            CHECK( isEnabledOption( command, CmdRenderOptions::RENDER_WIREFRAME ) );
        }
        CHECK( isEnabledOption( copy[0], CmdRenderOptions::RENDER_INDIRECT ) );
        CHECK_FALSE( isEnabledOption( copy[1], CmdRenderOptions::RENDER_INDIRECT ) );

        drawCommands.setRenderOptions( true, false );
        drawCommands.copyTo( copy );
        REQUIRE( copy.size() == 2u );
        CHECK( isEnabledOption( copy[0], CmdRenderOptions::RENDER_GEOMETRY ) );
        CHECK_FALSE( isEnabledOption( copy[0], CmdRenderOptions::RENDER_WIREFRAME ) );
    }

    TEST_CASE( "Threads that build the same node draw commands all see one finished build", "[renderer][node_draw_commands]" )
    {
        constexpr U32 ROUND_COUNT   = 500u;
        constexpr U32 COMMAND_COUNT = 32u;
        constexpr U32 THREAD_COUNT  = 4u;

        vector<std::unique_ptr<NodeDrawCommands>> rounds( ROUND_COUNT );
        for ( std::unique_ptr<NodeDrawCommands>& drawCommands : rounds )
        {
            drawCommands = std::make_unique<NodeDrawCommands>();
        }

        std::atomic<U32> buildCount{ 0u };
        std::atomic<U32> incompleteReads{ 0u };
        std::atomic<U32> arrivals{ 0u };
        std::array<std::thread, THREAD_COUNT> threads;
        for ( std::thread& thread : threads )
        {
            thread = std::thread( [&rounds, &buildCount, &incompleteReads, &arrivals]()
            {
                U32 expectedArrivals = 0u;
                for ( const std::unique_ptr<NodeDrawCommands>& drawCommands : rounds )
                {
                    // Start each round together, so that the threads really compete for the build
                    expectedArrivals += THREAD_COUNT;
                    arrivals.fetch_add( 1u );
                    while ( arrivals.load() < expectedArrivals )
                    {
                        std::this_thread::yield();
                    }

                    // Readers may arrive before, during or after the build, but must never see part of it
                    const size_t earlyCount = drawCommands->commands().size();
                    const bool hasCommands = drawCommands->buildOnce( [&buildCount]( GenericDrawCommandContainer& commandsOut )
                    {
                        buildCount.fetch_add( 1u );
                        AddCommands( commandsOut, COMMAND_COUNT );
                    } );

                    const std::span<const GenericDrawCommand> commands = drawCommands->commands();
                    if ( ( earlyCount != 0u && earlyCount != COMMAND_COUNT ) || !hasCommands ||
                         commands.size() != COMMAND_COUNT || commands.back()._cmd.indexCount != COMMAND_COUNT )
                    {
                        incompleteReads.fetch_add( 1u );
                    }
                }
            } );
        }
        for ( std::thread& thread : threads )
        {
            thread.join();
        }

        CHECK( buildCount.load() == ROUND_COUNT );
        CHECK( incompleteReads.load() == 0u );
    }
}
