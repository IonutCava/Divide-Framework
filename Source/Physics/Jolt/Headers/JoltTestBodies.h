// Copyright (c) 2026 DIVIDE-Studio
#pragma once
#ifndef DVD_PHYSICS_JOLT_TEST_BODIES_H_
#define DVD_PHYSICS_JOLT_TEST_BODIES_H_

#if defined( ENABLE_UNIT_TESTING )

namespace Divide
{

class JoltFluidVolumes;
class PhysicsJolt;

enum class JoltTestBodyKind : U8
{
    FIXED = 0,
    MOVING,
    NON_BLOCKING,
    /// Stays in place on the moving layer and only reports what overlaps it
    SENSOR
};

/// Bodies without a scene node in a running Jolt backend, for unit tests. No Jolt type crosses this interface.
class JoltTestBodies final : NonCopyable
{
public:
    static constexpr U32 INVALID_BODY = U32_MAX;

    explicit JoltTestBodies( PhysicsJolt& backend ) noexcept;

    /// Removes every body added here. Call it before the backend closes.
    void clear();

    /// INVALID_BODY when the world has no room
    [[nodiscard]] U32 addBox( JoltTestBodyKind kind, const float3& centre, const float3& halfExtents );
    /// Fixed one-sided triangles, three points each. INVALID_BODY when no mesh can be made of them.
    [[nodiscard]] U32 addMesh( std::span<const float3> triangles );

    [[nodiscard]] float3 position( U32 body ) const;
    [[nodiscard]] bool isActive( U32 body ) const;
    /// Metres per second
    [[nodiscard]] F32 speed( U32 body ) const;

    struct NonBlockingTotals
    {
        F32 _mass  = 0.f; ///< Kilograms
        U32 _count = 0u;
    };
    /// Over every non-blocking body in the backend, in the world or not
    [[nodiscard]] NonBlockingTotals nonBlockingTotals() const;
    /// Asks the physics library itself, so it also finds non-blocking bodies that the backend's own queries leave out
    [[nodiscard]] bool crossesNonBlocking( const float3& from, const float3& to ) const;

    void tick( U32 count );
    /// Ticks and returns how many contacts began meanwhile, those reported by sensors included
    [[nodiscard]] U32 tickCountingContacts( U32 count );
    /// Ticks with these fluid volumes instead of the backend's own and returns how many pushes they gave
    [[nodiscard]] U32 tickInFluid( JoltFluidVolumes& volumes, U32 count );

private:
    PhysicsJolt& _backend;
    vector<U32> _bodies;
};

} // namespace Divide

#endif // ENABLE_UNIT_TESTING

#endif //DVD_PHYSICS_JOLT_TEST_BODIES_H_
