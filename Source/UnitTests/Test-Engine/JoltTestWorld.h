// Copyright (c) 2026 DIVIDE-Studio

#pragma once
#ifndef DVD_TEST_JOLT_TEST_WORLD_H_
#define DVD_TEST_JOLT_TEST_WORLD_H_

#include "Core/Headers/Application.h"
#include "Core/Headers/PlatformContext.h"
#include "Physics/Jolt/Headers/Jolt.h"
#include "Physics/Jolt/Headers/JoltTestBodies.h"

namespace Divide
{
    /// A headless Jolt backend with bodies that belong to no scene node
    class JoltTestWorld
    {
    public:
        JoltTestWorld()
        {
            REQUIRE( _jolt.initPhysicsAPI( 1.f ) == ErrorCode::NO_ERR );
        }

        ~JoltTestWorld()
        {
            _bodies.clear();
            CHECK( _jolt.closePhysicsAPI() );
        }

        [[nodiscard]] PlatformContext& context() noexcept { return _context; }
        [[nodiscard]] PhysicsJolt& jolt() noexcept { return _jolt; }
        [[nodiscard]] JoltTestBodies& bodies() noexcept { return _bodies; }

        U32 addBox( const JoltTestBodyKind kind, const float3& centre, const float3& halfExtents )
        {
            const U32 body = _bodies.addBox( kind, centre, halfExtents );
            REQUIRE( body != JoltTestBodies::INVALID_BODY );
            return body;
        }

        U32 addGround()
        {
            return addBox( JoltTestBodyKind::FIXED, { 0.f, -0.5f, 0.f }, { 50.f, 0.5f, 50.f } );
        }

        void tick( const U32 count ) { _bodies.tick( count ); }
        [[nodiscard]] float3 position( const U32 body ) const { return _bodies.position( body ); }

    private:
        Application _app;
        PlatformContext _context{ _app };
        PhysicsJolt _jolt{ _context };
        JoltTestBodies _bodies{ _jolt };
    };
} // namespace Divide

#endif //DVD_TEST_JOLT_TEST_WORLD_H_
