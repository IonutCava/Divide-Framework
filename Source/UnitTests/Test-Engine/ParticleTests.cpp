// Copyright (c) 2026 DIVIDE-Studio

#include "UnitTests/unitTestCommon.h"

#include "Core/Headers/LoopTimingData.h"
#include "Dynamics/Entities/Particles/ConcreteGenerators/Headers/ParticleBoxGenerator.h"
#include "Dynamics/Entities/Particles/ConcreteGenerators/Headers/ParticleColourGenerator.h"
#include "Dynamics/Entities/Particles/ConcreteGenerators/Headers/ParticleSphereVelocityGenerator.h"
#include "Dynamics/Entities/Particles/ConcreteGenerators/Headers/ParticleTimeGenerator.h"
#include "Dynamics/Entities/Particles/ConcreteGenerators/Headers/ParticleVelocityFromPositionGenerator.h"
#include "Dynamics/Entities/Particles/ConcreteUpdaters/Headers/ParticleBasicColourUpdater.h"
#include "Dynamics/Entities/Particles/ConcreteUpdaters/Headers/ParticleBasicTimeUpdater.h"
#include "Dynamics/Entities/Particles/ConcreteUpdaters/Headers/ParticleEulerUpdater.h"
#include "Dynamics/Entities/Particles/ConcreteUpdaters/Headers/ParticleFloorUpdater.h"
#include "Dynamics/Entities/Particles/Headers/ParticleEmitter.h"
#include "Dynamics/Entities/Particles/Headers/ParticleSource.h"
#include "UnitTests/Test-Engine/AllocationTrackerTestAccess.h"

namespace Divide
{
    namespace
    {
        constexpr U32 kPosition = to_U32(ParticleDataProperties::PROPERTIES_POS);
        constexpr U32 kVelocity = to_U32(ParticleDataProperties::PROPERTIES_VEL);
        constexpr U32 kAcceleration = to_U32(ParticleDataProperties::PROPERTIES_ACC);
        constexpr U32 kColour = to_U32(ParticleDataProperties::PROPERTIES_COLOR);
        constexpr U32 kColourTransition = to_U32(ParticleDataProperties::PROPERTIES_COLOR_TRANS);
        constexpr U32 kAllChannels = kPosition | kVelocity | kAcceleration | kColour | kColourTransition;
    }

    TEST_CASE("Particle emission carries fractions and discards whole overflow", "[particles]")
    {
        ParticleData data(2u, kPosition);
        ParticleSource source(2.5f);

        source.emit(200'000u, data);
        CHECK(data.aliveCount() == 0u);
        source.emit(200'000u, data);
        CHECK(data.aliveCount() == 1u);
        source.emit(400'000u, data);
        CHECK(data.aliveCount() == 2u);

        source.emit(1'000'000u, data);
        CHECK(source.droppedCount() == 2u);
        data.kill(0u);
        CHECK(data.aliveCount() == 1u);
        source.emit(200'000u, data);
        CHECK(data.aliveCount() == 2u);
        CHECK(source.emittedCount() == 3u);
        CHECK(source.droppedCount() == 2u);
    }

#if DVD_ALLOCATION_TRACKING
    TEST_CASE("Particle first emission, saturation, and recycled slots allocate no heap memory", "[particles]")
    {
        using Tracker = Attorney::AllocationTrackerTest;
        Tracker::ResetSession();
        ParticleData data(32'768u, kAllChannels);
        ParticleSource source(0.f);
        source.setBurst(data.totalCount(), FIXED_UPDATE_RATE_US, 0u);
        auto lifetime = std::make_shared<ParticleTimeGenerator>();
        lifetime->_minTime = lifetime->_maxTime = 0.05f;
        source.addGenerator(lifetime);
        ParticleBasicTimeUpdater age;
        ParticleEulerUpdater integrate;
        ParticleFloorUpdater floor;
        ParticleBasicColourUpdater colour;

        REQUIRE(Tracker::BeginMidFrameTracking() != 0u);
        for (U32 tick = 0u; tick < 5u; ++tick)
        {
            source.queueBurst( 1u );
            source.emit(FIXED_UPDATE_RATE_US, data);
            age.update(FIXED_UPDATE_RATE_US, data);
            integrate.update(FIXED_UPDATE_RATE_US, data);
            floor.update(FIXED_UPDATE_RATE_US, data);
            colour.update(FIXED_UPDATE_RATE_US, data);
        }
        Tracker::SuspendMidFrameTracking();
        {
            Tracker::ScopedPresentationResume present{};
        }
        const Memory::FrameAllocationSnapshot snapshot = Tracker::EndMidFrameTracking(true, 5u);
        Tracker::ResetSession();

        REQUIRE(snapshot._valid);
        CHECK(snapshot._disallowed._count == 0u);
        CHECK(std::all_of(snapshot._allowed.begin(), snapshot._allowed.end(),
                          [](const Memory::AllocationBucket& bucket) { return bucket._count == 0u; }));
        CHECK(source.droppedCount() > 0u);
        CHECK(data.retiredCount() > 0u);
    }
#endif

    TEST_CASE("Particle burst schedules cross boundaries once", "[particles]")
    {
        ParticleData data(12u, kPosition);
        ParticleSource source;
        source.setBurst(2u, 100u, 40u);

        source.emit(0u, data);
        source.emit(39u, data);
        CHECK(data.aliveCount() == 0u);
        source.emit(1u, data);
        CHECK(data.aliveCount() == 2u);
        source.emit(99u, data);
        CHECK(data.aliveCount() == 2u);
        source.emit(1u, data);
        CHECK(data.aliveCount() == 4u);
        source.emit(250u, data);
        CHECK(data.aliveCount() == 8u);

        source.setBurst(2u, 0u);
        source.emit(0u, data);
        CHECK(data.aliveCount() == 8u);
        source.emit(1u, data);
        CHECK(data.aliveCount() == 10u);
        source.emit(1'000'000u, data);
        CHECK(data.aliveCount() == 10u);
    }

    TEST_CASE( "Queued particle bursts preserve live particles, rate carry and scheduled bursts", "[particles]" )
    {
        ParticleData data( 10u, kPosition );
        ParticleSource source( 2.f );
        source.setBurst( 2u, 500'000u, 500'000u );
        source.queueBurst( 1u );
        source.emit( 250'000u, data );
        REQUIRE( data.aliveCount() == 1u );
        data._position[0].x = 17.f;

        source.queueBurst( 1u );
        source.queueBurst( 2u );
        source.emit( 0u, data );
        CHECK( data.aliveCount() == 1u );
        source.emit( 250'000u, data );
        CHECK( data.aliveCount() == 7u );
        CHECK( data._position[0].x == 17.f );
        source.emit( 500'000u, data );
        CHECK( data.aliveCount() == 10u );
        CHECK( source.droppedCount() == 0u );
    }

    TEST_CASE( "Queued particle bursts discard overflow even when the pool is full", "[particles]" )
    {
        ParticleData data( 2u, kPosition );
        ParticleSource source;
        source.queueBurst( U32_MAX );
        source.queueBurst( 3u );
        source.emit( FIXED_UPDATE_RATE_US, data );
        REQUIRE( data.aliveCount() == 2u );
        source.queueBurst( 1u );
        source.emit( FIXED_UPDATE_RATE_US, data );
        CHECK( source.droppedCount() == to_U64( U32_MAX ) + 2u );
        data.kill( 0u );
        source.emit( FIXED_UPDATE_RATE_US, data );
        CHECK( data.aliveCount() == 1u );
    }

    TEST_CASE("Particle random samples follow the source seed and emission sequence", "[particles]")
    {
        ParticleData wholeBatch(12u, kAllChannels);
        ParticleData splitBatch(12u, kAllChannels);
        ParticleData differentSeed(12u, kAllChannels);
        auto box = std::make_shared<ParticleBoxGenerator>();
        box->halfExtent(float3{1.f, 2.f, 3.f});
        auto radialVelocity = std::make_shared<ParticleSphereVelocityGenerator>();
        radialVelocity->_minVel = 2.f;
        radialVelocity->_maxVel = 2.f;

        ParticleSource sourceA;
        ParticleSource sourceB;
        ParticleSource sourceC;
        for (ParticleSource* source : {&sourceA, &sourceB, &sourceC})
        {
            source->addGenerator(box);
            source->addGenerator(radialVelocity);
            source->setParticleSize(0.25f, 0.75f);
        }
        sourceA.setSeed(71u);
        sourceB.setSeed(71u);
        sourceC.setSeed(72u);

        sourceA.setBurst(12u, 0u);
        sourceA.emit(FIXED_UPDATE_RATE_US, wholeBatch);
        sourceC.setBurst(12u, 0u);
        sourceC.emit(FIXED_UPDATE_RATE_US, differentSeed);
        for (U32 i = 0u; i < 3u; ++i)
        {
            sourceB.queueBurst( 4u );
            sourceB.emit(FIXED_UPDATE_RATE_US, splitBatch);
        }

        REQUIRE(wholeBatch.aliveCount() == 12u);
        REQUIRE(splitBatch.aliveCount() == wholeBatch.aliveCount());
        CHECK(wholeBatch._position[0] != differentSeed._position[0]);
        for (U32 i = 0u; i < wholeBatch.aliveCount(); ++i)
        {
            for (U32 channel = 0u; channel < 4u; ++channel)
            {
                CHECK(wholeBatch._position[i][channel] == splitBatch._position[i][channel]);
                CHECK(wholeBatch._velocity[i][channel] == splitBatch._velocity[i][channel]);
            }
            CHECK(wholeBatch._velocity[i].xyz.length() == Catch::Approx(2.f));
            CHECK(wholeBatch._position[i].w >= 0.25f);
            CHECK(wholeBatch._position[i].w <= 0.75f);
        }
    }

    TEST_CASE("Ordered particle generators read local positions before spawn transforms", "[particles]")
    {
        ParticleData data(2u, kPosition | kVelocity);
        ParticleSource source;
        auto box = std::make_shared<ParticleBoxGenerator>();
        box->pos(float3{2.f, 1.f, -1.f});
        auto velocity = std::make_shared<ParticleVelocityFromPositionGenerator>();
        velocity->_offset = float3{1.f, 1.f, -1.f};
        velocity->_minScale = 2.f;
        velocity->_maxScale = 2.f;
        source.addGenerator(box);
        source.addGenerator(velocity);
        source.setParticleSize(0.25f, 0.25f);
        const quatf rotation{WORLD_Y_AXIS, Angle::to_RADIANS(Angle::DEGREES_F{90.f})};
        source.updateTransform(float3{10.f, 20.f, 30.f}, rotation, float3{2.f, 3.f, 4.f});

        source.setBurst(1u, 0u);
        source.emit(FIXED_UPDATE_RATE_US, data);
        REQUIRE(data.aliveCount() == 1u);
        CHECK(data._position[0].x == Catch::Approx(6.f));
        CHECK(data._position[0].y == Catch::Approx(23.f));
        CHECK(data._position[0].z == Catch::Approx(26.f));
        CHECK(data._position[0].w == 0.25f);
        CHECK(data._velocity[0].x == Catch::Approx(0.f).margin(1.e-5f));
        CHECK(data._velocity[0].y == 0.f);
        CHECK(data._velocity[0].z == Catch::Approx(-2.f));

        const float4 firstPosition = data._position[0];
        source.updateTransform(float3{30.f, 40.f, 50.f}, rotation, float3{2.f, 3.f, 4.f});
        source.setBurst(1u, 0u);
        source.emit(FIXED_UPDATE_RATE_US, data);
        REQUIRE(data.aliveCount() == 2u);
        CHECK(data._position[0] == firstPosition);
        CHECK(data._position[1] == firstPosition + float4(20.f, 20.f, 20.f, 0.f));
    }

    TEST_CASE("Particle lifetime rechecks swapped slots and resets reused channels", "[particles]")
    {
        ParticleData data(4u, kAllChannels);
        ParticleSource source;
        source.setBurst(4u, 0u);
        source.emit(FIXED_UPDATE_RATE_US, data);
        REQUIRE(data.aliveCount() == 4u);

        data._misc[0].x = 0.f;
        data._misc[1].x = 0.f;
        data._misc[3].x = 0.f;
        data._position[2].x = 10.f;
        data._previousY[2] = 2.f;
        data._velocity[2] = float4{3.f, 3.f, 3.f, 4.f};
        data._acceleration[2] = float4{4.f, 4.f, 4.f, 5.f};
        data._colour[2] = FColour4{0.4f};
        data._startColour[2] = FColour4{0.5f};
        data._endColour[2] = FColour4{0.6f};

        ParticleBasicTimeUpdater age;
        age.update(FIXED_UPDATE_RATE_US, data);
        REQUIRE(data.aliveCount() == 1u);
        CHECK(data.retiredCount() == 3u);
        CHECK(data._position[0].x == 10.f);
        CHECK(data._previousY[0] == 2.f);
        CHECK(data._velocity[0] == float4(3.f, 3.f, 3.f, 4.f));
        CHECK(data._acceleration[0] == float4(4.f, 4.f, 4.f, 5.f));
        CHECK(data._colour[0] == FColour4(0.4f));
        CHECK(data._startColour[0] == FColour4(0.5f));
        CHECK(data._endColour[0] == FColour4(0.6f));

        for (U32 repeat = 0u; repeat < 2u; ++repeat)
        {
            data.kill(0u);
            source.setBurst(1u, 0u);
            source.emit(FIXED_UPDATE_RATE_US, data);
            REQUIRE(data.aliveCount() == 1u);
            CHECK(data._position[0] == float4(0.f, 0.f, 0.f, 1.f));
            CHECK(data._previousY[0] == 0.f);
            CHECK(data._velocity[0] == VECTOR4_ZERO);
            CHECK(data._acceleration[0] == VECTOR4_ZERO);
            CHECK(data._misc[0] == float4(1.f, 0.f, 1.f, 0.f));
            CHECK(data._colour[0] == DefaultColours::WHITE);
            CHECK(data._startColour[0] == DefaultColours::WHITE);
            CHECK(data._endColour[0] == DefaultColours::WHITE);
            data._velocity[0] = float4{12.f};
            data._acceleration[0] = float4{12.f};
        }
    }

    TEST_CASE("Particle burst fills and drains while size and colour age independently", "[particles]")
    {
        constexpr U64 tickUS = 125'000u;
        ParticleData data(4u, kAllChannels);
        ParticleSource source;
        source.setBurst(4u, 1'000'000u);
        source.setParticleSize(0.25f, 0.25f);
        auto lifetime = std::make_shared<ParticleTimeGenerator>();
        lifetime->_minTime = 0.5f;
        lifetime->_maxTime = 0.5f;
        source.addGenerator(lifetime);
        auto colour = std::make_shared<ParticleColourGenerator>();
        colour->_minStartCol = colour->_maxStartCol = FColour4{0.f, 1.f, 0.5f, 1.f};
        colour->_minEndCol = colour->_maxEndCol = FColour4{1.f, 0.f, 0.5f, 0.f};
        source.addGenerator(colour);
        ParticleBasicTimeUpdater age;
        ParticleBasicColourUpdater tint;

        for (U32 tick = 1u; tick <= 8u; ++tick)
        {
            source.emit(tickUS, data);
            age.update(tickUS, data);
            tint.update(tickUS, data);
            REQUIRE(data.aliveCount() == (tick < 4u || tick == 8u ? 4u : 0u));
            if (tick == 2u)
            {
                CHECK(data._position[0].w == 0.25f);
                CHECK(data._misc[0].z == 2.f);
                CHECK(data._colour[0] == FColour4(0.5f));
            }
        }
    }

    TEST_CASE("Particle box spawns snap to grid points inside the box", "[particles]")
    {
        ParticleData data(256u, kPosition);
        ParticleSource source;
        source.setBurst(256u, 0u);
        auto box = std::make_shared<ParticleBoxGenerator>();
        box->pos(float3{10.f, 1.f, -2.f});
        box->halfExtent(float3{1.2f, 0.4999f, 1.f});
        box->spacing(float3{0.4f, 0.5f, 0.6f});
        source.addGenerator(box);
        source.emit(FIXED_UPDATE_RATE_US, data);
        REQUIRE(data.aliveCount() == 256u);

        // 1.2 m holds three steps of 0.4 m to each side. 1 m holds one of 0.6 m: the second would land outside.
        // 0.4999 m nearly holds a step of 0.5 m, so that point moves onto the side of the box.
        F32 maxX = 0.f, maxZ = 0.f;
        for (U32 i = 0u; i < data.aliveCount(); ++i)
        {
            const float3 offset = data._position[i].xyz - float3{10.f, 1.f, -2.f};
            CHECK(std::abs(offset.x / 0.4f - std::round(offset.x / 0.4f)) < 1e-3f);
            CHECK(std::abs(offset.z / 0.6f - std::round(offset.z / 0.6f)) < 1e-3f);
            CHECK(std::abs(offset.y) < 0.49995f);
            maxX = std::max(maxX, std::abs(offset.x));
            maxZ = std::max(maxZ, std::abs(offset.z));
        }
        CHECK(maxX == Catch::Approx(1.2f).margin(1e-3f));
        CHECK(maxZ == Catch::Approx(0.6f).margin(1e-3f));
    }

    TEST_CASE("Particle gravity integrates once per fixed step and floor bounces inward motion", "[particles]")
    {
        ParticleData data(1u, kPosition | kVelocity | kAcceleration);
        ParticleSource source;
        source.setBurst(1u, 0u);
        source.emit(FIXED_UPDATE_RATE_US, data);
        REQUIRE(data.aliveCount() == 1u);
        ParticleEulerUpdater euler;
        euler._gravityMultiplier = 0.5f;
        euler._globalAcceleration = float3{1.f, 0.f, 0.f};
        const float3 gravity{2.f, -10.f, 4.f};
        const F32 dt = Time::MicrosecondsToSeconds<F32>(FIXED_UPDATE_RATE_US);
        data._acceleration[0].set(3.f, -1.f, 0.f, 0.f);
        data._position[0].y = 0.501f;
        data._velocity[0].set(2.f, -3.f, 0.f, 0.f);

        euler.update(FIXED_UPDATE_RATE_US, data, gravity);
        CHECK(data._previousY[0] == 0.501f);
        CHECK(data._velocity[0].x == Catch::Approx(2.f + 5.f * dt));
        CHECK(data._velocity[0].y == Catch::Approx(-3.f - 6.f * dt));
        CHECK(data._velocity[0].z == Catch::Approx(2.f * dt));
        CHECK(data._position[0].x == Catch::Approx(data._velocity[0].x * dt));
        CHECK(data._position[0].y == Catch::Approx(0.501f + data._velocity[0].y * dt));
        CHECK(data._acceleration[0] == float4(3.f, -1.f, 0.f, 0.f));

        ParticleFloorUpdater floor;
        floor._bounceFactor = 0.25f;
        floor.update(FIXED_UPDATE_RATE_US, data);
        CHECK(data._position[0].y == 0.5f);
        CHECK(data._velocity[0].y == Catch::Approx((3.f + 6.f * dt) * 0.25f));
        CHECK(data._velocity[0].x == Catch::Approx(2.f + 5.f * dt));

        data._position[0].y = 0.4f;
        data._velocity[0].y = 1.f;
        euler.update(FIXED_UPDATE_RATE_US, data, gravity);
        floor.update(FIXED_UPDATE_RATE_US, data);
        CHECK(data._position[0].y == 0.5f);
        CHECK(data._velocity[0].y == Catch::Approx(1.f - 6.f * dt));
    }

    TEST_CASE("Particle setup detects missing channels across ordered operations", "[particles]")
    {
        ParticleData data(1u, kPosition | kColour);
        ParticleSource source;
        source.addGenerator(std::make_shared<ParticleBoxGenerator>());
        CHECK(data.hasChannels(source.requiredChannels()));

        source.addGenerator(std::make_shared<ParticleVelocityFromPositionGenerator>());
        CHECK_FALSE(data.hasChannels(source.requiredChannels()));
        CHECK_FALSE(data.hasChannels(ParticleEulerUpdater{}.requiredChannels()));
        CHECK_FALSE(data.hasChannels(ParticleBasicColourUpdater{}.requiredChannels()));
        CHECK(data.hasChannels(ParticleBasicTimeUpdater{}.requiredChannels()));

        data.generateParticles(1u, kAllChannels);
        CHECK(data.hasChannels(source.requiredChannels()));
        CHECK(data.hasChannels(ParticleEulerUpdater{}.requiredChannels()));
        CHECK(data.hasChannels(ParticleBasicColourUpdater{}.requiredChannels()));
        data._startColour.clear();
        CHECK_FALSE(data.hasChannels(ParticleBasicColourUpdater{}.requiredChannels()));
    }

    TEST_CASE("Particle source attach is exclusive", "[particles]")
    {
        auto source = std::make_shared<ParticleSource>(1.f);
        REQUIRE(source->attach());
        CHECK_FALSE(source->attach());
        source->detach();
        CHECK(source->attach());
    }

    TEST_CASE( "Particle source detach clears emission remainder and pending bursts", "[particles]" )
    {
        ParticleData first(4u, kPosition);
        ParticleData second(4u, kPosition);
        auto source = std::make_shared<ParticleSource>(1.f);
        REQUIRE(source->attach());
        source->emit(500'000u, first);
        CHECK(first.aliveCount() == 0u);
        source->queueBurst( 2u );
        source->detach();
        REQUIRE(source->attach());
        source->emit(500'000u, second);
        CHECK(second.aliveCount() == 0u);
        source->emit(500'000u, second);
        CHECK(second.aliveCount() == 1u);
    }

    TEST_CASE("Particle emitter releaseSources detaches owned sources", "[particles]")
    {
        ParticleEmitter emitter{ ResourceDescriptor<ParticleEmitter>{ "particle_source_release" } };
        auto source = std::make_shared<ParticleSource>(1.f);
        emitter.addSource(source);
        CHECK_FALSE(source->attach());
        emitter.releaseSources();
        CHECK(source->attach());
    }
}
