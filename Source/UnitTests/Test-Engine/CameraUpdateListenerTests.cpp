// Copyright (c) 2026 DIVIDE-Studio

#include "UnitTests/unitTestCommon.h"
#include "Rendering/Camera/Headers/Camera.h"

namespace Divide
{
    namespace
    {
        void MoveAndUpdate( Camera& camera, const F32 x )
        {
            camera.setEye( float3{ x, 0.f, 0.f } );
            auto updated = camera.updateLookAt();
            DIVIDE_UNUSED( updated );
        }
    }

    TEST_CASE( "Removed camera update listeners stop running", "[camera]" )
    {
        Camera* camera = Camera::CreateCamera( "camera-update-listener-test", Camera::Mode::FREE_FLY );
        SCOPE_EXIT { Camera::DestroyCamera( camera ); };

        U32 removedCalls = 0u;
        U32 keptCalls = 0u;
        const U32 removedId = camera->addUpdateListener( [&removedCalls]( const Camera& ) { ++removedCalls; } );
        const U32 keptId = camera->addUpdateListener( [&keptCalls]( const Camera& ) { ++keptCalls; } );
        REQUIRE( removedId != 0u );
        REQUIRE( keptId != 0u );
        REQUIRE( removedId != keptId );

        MoveAndUpdate( *camera, 1.f );
        REQUIRE( keptCalls > 0u );
        CHECK( removedCalls == keptCalls );

        CHECK( camera->removeUpdateListener( removedId ) );
        CHECK_FALSE( camera->removeUpdateListener( removedId ) );

        const U32 removedCallsAtRemoval = removedCalls;
        const U32 keptCallsAtRemoval = keptCalls;
        MoveAndUpdate( *camera, 2.f );
        CHECK( removedCalls == removedCallsAtRemoval );
        CHECK( keptCalls > keptCallsAtRemoval );

        // A slot re-registered after removal gets a fresh id and only the new listener runs.
        U32 reAddedCalls = 0u;
        const U32 reAddedId = camera->addUpdateListener( [&reAddedCalls]( const Camera& ) { ++reAddedCalls; } );
        CHECK( reAddedId != removedId );

        const U32 keptCallsBeforeReAdd = keptCalls;
        MoveAndUpdate( *camera, 3.f );
        CHECK( removedCalls == removedCallsAtRemoval );
        CHECK( reAddedCalls > 0u );
        CHECK( reAddedCalls == keptCalls - keptCallsBeforeReAdd );

        CHECK( camera->removeUpdateListener( reAddedId ) );
        CHECK( camera->removeUpdateListener( keptId ) );
    }
} // namespace Divide
