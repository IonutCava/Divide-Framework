// Copyright (c) 2026 DIVIDE-Studio

#include "UnitTests/unitTestCommon.h"
#include "AI/ActionInterface/CustomGOAP/Planner.h"

namespace Divide
{
    namespace
    {
        constexpr I32 HAS_AXE = 1;
        constexpr I32 HAS_WOOD = 2;
        constexpr I32 HAS_FIRE = 3;
    }

    TEST_CASE( "GOAP world states compare equal regardless of insertion order", "[ai][goap]" )
    {
        goap::WorldState a;
        a.setVariable( HAS_WOOD, true );
        a.setVariable( HAS_AXE, false );

        goap::WorldState b;
        b.setVariable( HAS_AXE, false );
        b.setVariable( HAS_WOOD, true );

        CHECK( a == b );

        b.setVariable( HAS_AXE, true );
        CHECK_FALSE( a == b );
    }

    TEST_CASE( "GOAP goal matching treats a missing variable as unmet", "[ai][goap]" )
    {
        goap::WorldState goal;
        goal.setVariable( HAS_FIRE, true );

        goap::WorldState empty;
        CHECK_FALSE( empty.meetsGoal( goal ) );
        CHECK( empty.distanceTo( goal ) == 1 );

        goap::WorldState lit;
        lit.setVariable( HAS_FIRE, true );
        lit.setVariable( HAS_AXE, false );
        CHECK( lit.meetsGoal( goal ) );
        CHECK( lit.distanceTo( goal ) == 0 );
        CHECK( lit.getVariable( HAS_FIRE ) );
        CHECK_FALSE( lit.getVariable( HAS_AXE ) );
    }

    TEST_CASE( "GOAP action eligibility treats a missing precondition variable as unmet", "[ai][goap]" )
    {
        goap::Action chop( "chop", 1 );
        chop.setPrecondition( HAS_AXE, true );
        chop.setEffect( HAS_WOOD, true );

        goap::WorldState noAxeKnown;
        CHECK_FALSE( chop.eligibleFor( noAxeKnown ) );

        goap::WorldState withAxe;
        withAxe.setVariable( HAS_AXE, true );
        REQUIRE( chop.eligibleFor( withAxe ) );

        const goap::WorldState after = chop.actOn( withAxe );
        CHECK( after.getVariable( HAS_WOOD ) );
        CHECK( after.getVariable( HAS_AXE ) );
    }

    TEST_CASE( "GOAP planner returns the cheapest action chain in reverse order", "[ai][goap]" )
    {
        goap::Action getAxe( "getAxe", 1 );
        getAxe.setPrecondition( HAS_AXE, false );
        getAxe.setEffect( HAS_AXE, true );

        goap::Action chop( "chop", 1 );
        chop.setPrecondition( HAS_AXE, true );
        chop.setEffect( HAS_WOOD, true );

        goap::Action gatherByHand( "gatherByHand", 10 );
        gatherByHand.setEffect( HAS_WOOD, true );

        goap::Action light( "light", 1 );
        light.setPrecondition( HAS_WOOD, true );
        light.setEffect( HAS_FIRE, true );

        goap::WorldState start;
        start.setVariable( HAS_AXE, false );
        start.setVariable( HAS_WOOD, false );
        start.setVariable( HAS_FIRE, false );

        goap::WorldState goal;
        goal.setVariable( HAS_FIRE, true );

        const vector<const goap::Action*> actions{ &gatherByHand, &light, &chop, &getAxe };

        goap::Planner planner;
        const vector<const goap::Action*> plan = planner.plan( start, goal, actions );

        REQUIRE( plan.size() == 3u );
        CHECK( plan[0] == &light );
        CHECK( plan[1] == &chop );
        CHECK( plan[2] == &getAxe );
    }
} // namespace Divide
