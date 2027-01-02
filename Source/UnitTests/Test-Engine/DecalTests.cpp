// Copyright (c) 2026 DIVIDE-Studio
#include "UnitTests/unitTestCommon.h"
#include "EditorComponentTestAccess.h"

#include "Rendering/Decals/Headers/DecalPool.h"
#include "Rendering/Decals/Headers/DecalSpawnQueue.h"
#include "Rendering/Decals/Headers/DecalStore.h"
#include "Rendering/Decals/Headers/DecalDefinitionAsset.h"
#include "Core/Headers/Application.h"
#include "Core/Headers/PlatformContext.h"
#include "ECS/Components/Headers/DecalComponent.h"
#include "ECS/Components/Headers/EditorComponent.h"
#include "ECS/Systems/Headers/DecalSystem.h"
#include "Editor/Headers/DecalDefinitionPicker.h"
#include "Editor/Widgets/DockedWindows/Headers/PropertyWindowEdits.h"
#include "Environment/Vegetation/Headers/Vegetation.h"
#include "Geometry/Material/Headers/Material.h"
#include "Platform/File/Headers/FileManagement.h"
#include "Rendering/Camera/Headers/CameraSnapshot.h"
#include "Utility/Headers/XMLNode.h"
#include <ECS/ComponentManager.h>
#include <ECS/Engine.h>
#include <ECS/EntityManager.h>

namespace DecalTests
{
using namespace Divide;
using namespace Divide::Decals;

namespace
{
    /// An axis-aligned box view volume of the given half extent around the origin, eye at the origin
    [[nodiscard]] CameraSnapshot BoxCamera( const F32 halfExtent )
    {
        CameraSnapshot camera{};
        camera._eye.set( 0.f, 0.f, 0.f );
        camera._frustumPlanes[0] = Plane<F32>( 1.f, 0.f, 0.f, halfExtent );
        camera._frustumPlanes[1] = Plane<F32>( -1.f, 0.f, 0.f, halfExtent );
        camera._frustumPlanes[2] = Plane<F32>( 0.f, 1.f, 0.f, halfExtent );
        camera._frustumPlanes[3] = Plane<F32>( 0.f, -1.f, 0.f, halfExtent );
        camera._frustumPlanes[4] = Plane<F32>( 0.f, 0.f, 1.f, halfExtent );
        camera._frustumPlanes[5] = Plane<F32>( 0.f, 0.f, -1.f, halfExtent );
        return camera;
    }

    [[nodiscard]] Placement PlacementAt( const float3& position, const U16 definition = 0u )
    {
        Placement placement{};
        placement._position = position;
        placement._definition = definition;
        return placement;
    }

    struct CullBuffers
    {
        std::vector<U64> _scratch = std::vector<U64>( Config::Decals::MAX_ACTIVE_DECALS );
        std::vector<U32> _visible = std::vector<U32>( Config::Decals::MAX_VISIBLE_DECALS_PER_VIEW );
    };

    [[nodiscard]] bool RangesCover( const std::span<const UploadRange> ranges, const size_t offset, const size_t size )
    {
        for ( const UploadRange& range : ranges )
        {
            if ( range._offset <= offset && offset + size <= range._offset + range._size )
            {
                return true;
            }
        }
        return false;
    }

    void AcknowledgeAll( DecalStore& store, const U32 ringSlot, const std::span<const UploadRange> ranges )
    {
        for ( const UploadRange& range : ranges )
        {
            store.acknowledgeUploadRange( ringSlot, range );
        }
    }
}

TEST_CASE( "Decal GPU layouts match the shader structs", "[decals]" )
{
    const RecordGPU record{};
    const auto recordOffset = [&record]( const void* member )
    {
        return static_cast<size_t>( static_cast<const Byte*>( member ) - reinterpret_cast<const Byte*>( &record ) );
    };
    CHECK( sizeof( RecordGPU ) == 96u );
    CHECK( recordOffset( &record._worldToDecal ) == 0u );
    CHECK( recordOffset( &record._uvScaleOffset ) == 48u );
    CHECK( recordOffset( &record._tintOpacity ) == 64u );
    CHECK( recordOffset( &record._packed ) == 80u );

    const DefinitionGPU definition{};
    const auto definitionOffset = [&definition]( const void* member )
    {
        return static_cast<size_t>( static_cast<const Byte*>( member ) - reinterpret_cast<const Byte*>( &definition ) );
    };
    CHECK( sizeof( DefinitionGPU ) == 48u );
    CHECK( definitionOffset( &definition._fades ) == 0u );
    CHECK( definitionOffset( &definition._parallax ) == 16u );
    CHECK( definitionOffset( &definition._strengths ) == 32u );
    CHECK( definitionOffset( &definition._blendModes ) == 40u );
    CHECK( definitionOffset( &definition._layers ) == 44u );

    CHECK( DecalStore::BUFFER_BYTES == DecalStore::RECORDS_BYTES + DecalStore::DEFINITIONS_BYTES );
    CHECK( DecalStore::RECORDS_BYTES % 16u == 0u );
}

TEST_CASE( "Decal records pack the world-to-decal rows and the packed word", "[decals]" )
{
    Placement placement = PlacementAt( float3( 1.f, 2.f, 3.f ), 7u );
    placement._size.set( 2.f, 4.f, 0.5f );
    placement._flags = 0x5u;
    placement._spawnTimeMS = 1234u;
    placement._lifetimeMS = 5000.f;
    placement._fadeOutMS = 250.f;

    const RecordGPU record = PackRecord( placement, 0x3u );
    CHECK( record._worldToDecal[0].x == Catch::Approx( 0.5f ) );
    CHECK( record._worldToDecal[0].w == Catch::Approx( -0.5f ) );
    CHECK( record._worldToDecal[1].y == Catch::Approx( 0.25f ) );
    CHECK( record._worldToDecal[1].w == Catch::Approx( -0.5f ) );
    CHECK( record._worldToDecal[2].z == Catch::Approx( 2.f ) );
    CHECK( record._worldToDecal[2].w == Catch::Approx( -6.f ) );

    CHECK( ( record._packed.z & 0xFFFFu ) == 7u );
    CHECK( ( ( record._packed.z >> 16u ) & 0xFFu ) == 0x5u );
    CHECK( ( record._packed.z >> 24u ) == 0x3u );
    CHECK( record._packed.x == 1234u );
    CHECK( std::bit_cast<F32>( record._packed.y ) == 5000.f );
    CHECK( std::bit_cast<F32>( record._packed.w ) == 250.f );
}

TEST_CASE( "Decal definitions pack strengths, blend modes and layers", "[decals]" )
{
    Definition definition{};
    definition._strengths = { 1.f, 0.5f, 0.f, 2.f, -1.f, 1.f };
    definition._blendModes[to_base( Channel::ROUGHNESS )] = BlendMode::ADD;
    definition._blendModes[to_base( Channel::EMISSIVE )] = BlendMode::MULTIPLY;
    definition._colourLayer = 4u;
    definition._normalLayer = 5u;
    definition._flags = DefinitionFlags::HAS_HEIGHT;

    const DefinitionGPU entry = PackDefinition( definition );
    CHECK( ( entry._strengths.x & 0xFFu ) == 255u );
    CHECK( ( ( entry._strengths.x >> 8u ) & 0xFFu ) == 128u );
    CHECK( ( ( entry._strengths.x >> 16u ) & 0xFFu ) == 0u );
    CHECK( ( entry._strengths.x >> 24u ) == 255u );
    CHECK( ( entry._strengths.y & 0xFFu ) == 0u );
    CHECK( ( ( entry._strengths.y >> 8u ) & 0xFFu ) == 255u );

    CHECK( ( ( entry._blendModes >> ( 4u * to_base( Channel::ROUGHNESS ) ) ) & 0xFu ) == to_base( BlendMode::ADD ) );
    CHECK( ( ( entry._blendModes >> ( 4u * to_base( Channel::EMISSIVE ) ) ) & 0xFu ) == to_base( BlendMode::MULTIPLY ) );
    CHECK( ( ( entry._blendModes >> ( 4u * to_base( Channel::ALBEDO ) ) ) & 0xFu ) == to_base( BlendMode::ALPHA ) );

    CHECK( ( entry._layers & 0xFFu ) == 4u );
    CHECK( ( ( entry._layers >> 8u ) & 0xFFu ) == 5u );
    CHECK( ( ( entry._layers >> 16u ) & 0xFFu ) == NO_LAYER );
    CHECK( ( entry._layers >> 24u ) == DefinitionFlags::HAS_HEIGHT );

    CHECK( entry._fades.x == Catch::Approx( std::cos( Angle::to_RADIANS( definition._angleFadeStart ).value ) ) );
}

TEST_CASE( "Attachment dimensions follow rotated axes and reflected depth", "[decals]" )
{
    Placement world{};
    REQUIRE( ResolveAttachmentAxes( WORLD_Z_NEG_AXIS, WORLD_Y_AXIS, WORLD_X_NEG_AXIS * 2.f, world ) );
    CHECK( world._axisZ == WORLD_X_NEG_AXIS );
    CHECK( world._size == float3( 1.f, 1.f, 2.f ) );
    CHECK_FALSE( ResolveAttachmentAxes( WORLD_X_AXIS, VECTOR3_ZERO, WORLD_Z_AXIS, world ) );
}

TEST_CASE( "Evicting an attachment releases its owner without deleting the replacement", "[decals]" )
{
    const auto store = std::make_unique<DecalStore>();
    const auto queue = std::make_unique<SpawnQueue>();
    REQUIRE( store->addDefinition( {} ) == 0u );
    const auto resolve = []( const I64, Placement& )
    {
        return true;
    };
    REQUIRE( queue->push( 0u, {}, 1 ) );
    queue->apply( *store, 0u, resolve );
    for ( U32 i = 0u; i < Config::Decals::MAX_TRANSIENT_DECALS; ++i )
    {
        REQUIRE( queue->push( 0u, {}, -1 ) );
        queue->apply( *store, i, resolve );
    }
    queue->apply( *store, 2000u, []( const I64, Placement& )
    {
        return false;
    } );
    CHECK( store->evictedCount() == 1u );
    CHECK( store->transientCount() == Config::Decals::MAX_TRANSIENT_DECALS );
}

TEST_CASE( "Requester order survives worker completion and owner ID changes", "[decals]" )
{
    for ( const bool reverse : { false, true } )
    {
        const auto store = std::make_unique<DecalStore>();
        const auto queue = std::make_unique<SpawnQueue>();
        REQUIRE( store->addDefinition( {} ) == 0u );
        const auto submit = [&queue, reverse]( const U32 key )
        {
            const I64 owner = reverse ? 3 - key : key;
            REQUIRE( queue->push( key, PlacementAt( WORLD_X_AXIS * to_F32( key ) ), owner ) );
            REQUIRE( queue->push( key, PlacementAt( WORLD_Y_AXIS * to_F32( key ) ), owner ) );
        };
        submit( reverse ? 2u : 1u );
        submit( reverse ? 1u : 2u );
        float3 translation = WORLD_Z_AXIS;
        const auto resolve = [&translation]( const I64, Placement& placementInOut )
        {
            placementInOut._position += translation;
            return true;
        };
        queue->apply( *store, 10u, resolve );
        constexpr U32 FIRST = DecalStore::AUTHORED_SLOT_COUNT;
        REQUIRE( store->transientCount() == 4u );
        CHECK( store->placement( FIRST )._position == WORLD_X_AXIS + translation );
        CHECK( store->placement( FIRST + 1u )._position == WORLD_Y_AXIS + translation );
        CHECK( store->placement( FIRST + 2u )._position == WORLD_X_AXIS * 2.f + translation );
        translation *= 3.f;
        queue->apply( *store, 20u, resolve );
        CHECK( store->placement( FIRST )._position == WORLD_X_AXIS + translation );
        CHECK( store->placement( FIRST )._spawnTimeMS == 10u );
        queue->apply( *store, 30u, []( const I64, Placement& )
        {
            return false;
        } );
        CHECK( store->liveCount() == 0u );
    }
}

TEST_CASE( "Spawn buffers bound each producer and reset discards pending work", "[decals]" )
{
    const auto store = std::make_unique<DecalStore>();
    const auto queue = std::make_unique<SpawnQueue>();
    REQUIRE( store->addDefinition( {} ) == 0u );
    for ( U32 i = 0u; i < Config::Decals::MAX_SPAWNS_PER_REQUESTER; ++i )
    {
        REQUIRE( queue->push( 0u, {}, -1 ) );
    }
    CHECK_FALSE( queue->push( 0u, {}, -1 ) );
    CHECK_FALSE( queue->push( Config::Decals::MAX_SPAWN_REQUESTERS, {}, -1 ) );
    CHECK( queue->push( 1u, {}, -1 ) );
    queue->clear();
    queue->apply( *store, 0u, []( const I64, Placement& )
    {
        return false;
    } );
    CHECK( store->liveCount() == 0u );
}

TEST_CASE( "Transient decals reuse holes before evicting the oldest survivor", "[decals]" )
{
    const auto store = std::make_unique<DecalStore>();
    Placement placement = PlacementAt( VECTOR3_ZERO );
    REQUIRE( store->addTransient( placement, 0u ) == INVALID_SLOT );
    REQUIRE( store->addDefinition( {} ) == 0u );
    const U32 authored = store->addAuthored( placement );
    REQUIRE( authored != INVALID_SLOT );

    std::array<U32, Config::Decals::MAX_TRANSIENT_DECALS> slots{};
    for ( U32& slot : slots )
    {
        slot = store->addTransient( placement, 42u );
        REQUIRE( slot != INVALID_SLOT );
        REQUIRE( slot >= DecalStore::AUTHORED_SLOT_COUNT );
    }
    placement._size.x = 0.f;
    CHECK( store->addTransient( placement, 45u ) == INVALID_SLOT );
    CHECK( store->evictedCount() == 0u );
    placement._size.x = 1.f;
    REQUIRE( store->remove( slots[1] ) );
    CHECK( store->addTransient( placement, 46u ) == slots[1] );
    CHECK( store->evictedCount() == 0u );
    CHECK( store->addTransient( placement, 47u ) == slots[0] );
    CHECK( store->addTransient( placement, 48u ) == slots[2] );
    CHECK( store->evictedCount() == 2u );
    CHECK( store->spawnedCount() == slots.size() + 3u );
    CHECK( store->transientCount() == slots.size() );
    CHECK( store->placement( slots[0] )._spawnTimeMS == 47u );
    CHECK( store->freeAuthoredCount() == DecalStore::AUTHORED_SLOT_COUNT - 1u );

    store->clearTransients();
    CHECK( store->liveCount() == 1u );
    CHECK( store->isLive( authored ) );
    CHECK( store->transientCount() == 0u );
    CHECK( store->addTransient( placement, 0u ) != INVALID_SLOT );
}

TEST_CASE( "Fixed steps expire transients identically across presentation schedules", "[decals]" )
{
    for ( const U32 stepsPerFrame : { 1u, 3u } )
    {
        const auto store = std::make_unique<DecalStore>();
        const auto queue = std::make_unique<SpawnQueue>();
        REQUIRE( store->addDefinition( {} ) == 0u );
        CullBuffers buffers;
        U32 now = U32_MAX - 20u;
        for ( U32 frame = 0u; frame < 6u / stepsPerFrame; ++frame )
        {
            for ( U32 step = 0u; step < stepsPerFrame; ++step )
            {
                store->expireTransients( now );
                Placement impact{};
                impact._lifetimeMS = 30.f;
                REQUIRE( queue->push( 0u, impact, -1 ) );
                queue->apply( *store, now, []( const I64, Placement& )
                {
                    return false;
                } );
                CHECK( store->transientCount() == std::min( 3u, frame * stepsPerFrame + step + 1u ) );
                now += 10u;
            }
            const ViewCullResult view = store->cullView( BoxCamera( 50.f ), 3u, buffers._scratch, buffers._visible );
            REQUIRE( view._visible == store->transientCount() );
            for ( U32 i = 0u; i < view._visible; ++i )
            {
                CHECK( store->placement( buffers._visible[i] )._spawnTimeMS == now - ( view._visible - i ) * 10u );
            }
        }
    }
}

TEST_CASE( "Transient expiry follows game time independently of insertion order", "[decals]" )
{
    const auto store = std::make_unique<DecalStore>();
    REQUIRE( store->addDefinition( {} ) == 0u );
    Placement placement = PlacementAt( VECTOR3_ZERO );
    placement._lifetimeMS = 5'000'000'000.f;
    CHECK( store->addTransient( placement, 0u ) == INVALID_SLOT );
    placement._lifetimeMS = 20.f;
    const U32 first = store->addTransient( placement, 100u );
    placement._lifetimeMS = 0.f;
    const U32 permanent = store->addTransient( placement, 101u );
    placement._lifetimeMS = 5.f;
    const U32 last = store->addTransient( placement, 102u );
    REQUIRE( store->update( last, PlacementAt( WORLD_X_AXIS ) ) );
    CHECK( store->placement( last )._spawnTimeMS == 102u );
    store->expireTransients( 106u );
    store->expireTransients( 106u );
    CHECK( store->transientCount() == 3u );
    store->expireTransients( 107u );
    CHECK_FALSE( store->isLive( last ) );
    CHECK( store->isLive( first ) );
    CHECK( store->addTransient( placement, 115u ) == last );
    store->expireTransients( 120u );
    CHECK( store->transientCount() == 1u );
    CHECK( store->isLive( permanent ) );
    CHECK( store->evictedCount() == 0u );

    placement._lifetimeMS = 1.f;
    const U32 brief = store->addTransient( placement, 1u << 25u );
    REQUIRE( store->isLive( brief ) );
    store->expireTransients( ( 1u << 25u ) + 1u );
    CHECK_FALSE( store->isLive( brief ) );
}

TEST_CASE( "Decal store rejects unknown definitions and reuses freed slots", "[decals]" )
{
    const auto store = std::make_unique<DecalStore>();
    CHECK( store->addAuthored( PlacementAt( VECTOR3_ZERO ) ) == INVALID_SLOT );

    const U16 definition = store->addDefinition( {} );
    REQUIRE( definition == 0u );

    const U32 a = store->addAuthored( PlacementAt( VECTOR3_ZERO ) );
    const U32 b = store->addAuthored( PlacementAt( VECTOR3_ZERO ) );
    REQUIRE( a != INVALID_SLOT );
    REQUIRE( b != INVALID_SLOT );
    CHECK( a != b );
    CHECK( store->liveCount() == 2u );

    CHECK( store->remove( a ) );
    CHECK_FALSE( store->remove( a ) );
    CHECK_FALSE( store->isLive( a ) );
    CHECK( store->isLive( b ) );
    CHECK( store->liveCount() == 1u );
    CHECK( store->record( a )._tintOpacity.a == 0.f );
    CHECK_FALSE( store->update( a, PlacementAt( VECTOR3_ZERO ) ) );

    const U32 reused = store->addAuthored( PlacementAt( VECTOR3_ZERO ) );
    CHECK( reused == a );
    CHECK( store->liveCount() == 2u );
}

TEST_CASE( "Decal store rejects placements whose size is not finite and positive", "[decals]" )
{
    const auto store = std::make_unique<DecalStore>();
    REQUIRE( store->addDefinition( {} ) == 0u );

    const std::array<float3, 4> invalidSizes{
        float3( 1.f, 1.f, 0.f ),
        float3( 1.f, -1.f, 1.f ),
        float3( std::numeric_limits<F32>::quiet_NaN(), 1.f, 1.f ),
        float3( 1.f, 1.f, std::numeric_limits<F32>::infinity() )
    };

    const Placement valid = PlacementAt( float3( 2.f, 0.f, 0.f ) );
    const U32 slot = store->addAuthored( valid );
    REQUIRE( slot != INVALID_SLOT );
    const RecordGPU before = store->record( slot );

    for ( const float3& size : invalidSizes )
    {
        Placement placement = PlacementAt( VECTOR3_ZERO );
        placement._size = size;
        CHECK( store->addAuthored( placement ) == INVALID_SLOT );
        CHECK_FALSE( store->update( slot, placement ) );
    }

    CHECK( store->liveCount() == 1u );
    CHECK( std::memcmp( &store->record( slot ), &before, sizeof( RecordGPU ) ) == 0 );
}

TEST_CASE( "Decal store fills every authored slot and stops", "[decals]" )
{
    const auto store = std::make_unique<DecalStore>();
    REQUIRE( store->addDefinition( {} ) == 0u );

    for ( U32 i = 0u; i < DecalStore::AUTHORED_SLOT_COUNT; ++i )
    {
        const U32 slot = store->addAuthored( PlacementAt( VECTOR3_ZERO ) );
        REQUIRE( slot < DecalStore::AUTHORED_SLOT_COUNT );
    }
    CHECK( store->addAuthored( PlacementAt( VECTOR3_ZERO ) ) == INVALID_SLOT );
    CHECK( store->liveCount() == DecalStore::AUTHORED_SLOT_COUNT );
}

TEST_CASE( "Decal definitions cap at the table size and repack records when their mask changes", "[decals]" )
{
    const auto store = std::make_unique<DecalStore>();
    for ( U32 i = 0u; i < Config::Decals::MAX_DECAL_DEFINITIONS; ++i )
    {
        REQUIRE( store->addDefinition( {} ) == i );
    }
    CHECK( store->addDefinition( {} ) == INVALID_DEFINITION );
    CHECK_FALSE( store->updateDefinition( to_U16( Config::Decals::MAX_DECAL_DEFINITIONS ), {} ) );

    const U32 slot = store->addAuthored( PlacementAt( VECTOR3_ZERO, 3u ) );
    REQUIRE( slot != INVALID_SLOT );
    CHECK( ( store->record( slot )._packed.z >> 24u ) == DEFAULT_LAYER_MASK );

    Definition changed{};
    changed._projectsOntoMask = 0x6u;
    CHECK( store->updateDefinition( 3u, changed ) );
    CHECK( ( store->record( slot )._packed.z >> 24u ) == 0x6u );
}

TEST_CASE( "Decal definitions accept only alpha blending for normals", "[decals]" )
{
    const auto store = std::make_unique<DecalStore>();

    Definition multipliedNormal{};
    multipliedNormal._blendModes[to_base( Channel::NORMAL )] = BlendMode::MULTIPLY;
    CHECK( store->addDefinition( multipliedNormal ) == INVALID_DEFINITION );

    Definition outOfRange{};
    outOfRange._blendModes[to_base( Channel::ALBEDO )] = BlendMode::COUNT;
    CHECK( store->addDefinition( outOfRange ) == INVALID_DEFINITION );

    Definition multipliedAlbedo{};
    multipliedAlbedo._blendModes[to_base( Channel::ALBEDO )] = BlendMode::MULTIPLY;
    const U16 index = store->addDefinition( multipliedAlbedo );
    REQUIRE( index == 0u );
    CHECK_FALSE( store->updateDefinition( index, multipliedNormal ) );
    CHECK( ( ( store->definitionGPU( index )._blendModes >> ( 4u * to_base( Channel::ALBEDO ) ) ) & 0xFu ) == to_base( BlendMode::MULTIPLY ) );
    CHECK( store->definitionCount() == 1u );
}

TEST_CASE( "Decal uploads reach every ring copy and then stop", "[decals]" )
{
    constexpr U32 ringLength = 4u;
    const auto store = std::make_unique<DecalStore>();
    std::array<UploadRange, DecalStore::MAX_UPLOAD_RANGES> ranges{};

    REQUIRE( store->addDefinition( {} ) == 0u );
    const U32 slot = store->addAuthored( PlacementAt( VECTOR3_ZERO ) );
    REQUIRE( slot != INVALID_SLOT );

    const size_t recordOffset = slot * sizeof( RecordGPU );
    for ( U32 ringSlot = 0u; ringSlot < ringLength; ++ringSlot )
    {
        const U32 count = store->collectUploadRanges( ringSlot, 1u, ranges );
        CAPTURE( ringSlot );
        CHECK( RangesCover( { ranges.data(), count }, recordOffset, sizeof( RecordGPU ) ) );
        CHECK( RangesCover( { ranges.data(), count }, DecalStore::RECORDS_BYTES, sizeof( DefinitionGPU ) ) );
        AcknowledgeAll( *store, ringSlot, { ranges.data(), count } );
        CHECK( store->collectUploadRanges( ringSlot, 1u, ranges ) == 0u );
    }

    // A change after a quiet period dirties that record in every ring slot only
    REQUIRE( store->update( slot, PlacementAt( float3( 1.f, 0.f, 0.f ) ) ) );
    for ( U32 ringSlot = 0u; ringSlot < ringLength; ++ringSlot )
    {
        CAPTURE( ringSlot );
        const U32 count = store->collectUploadRanges( ringSlot, 1u, ranges );
        REQUIRE( count == 1u );
        CHECK( ranges[0]._offset == recordOffset );
        CHECK( ranges[0]._size == sizeof( RecordGPU ) );
        AcknowledgeAll( *store, ringSlot, { ranges.data(), count } );
        CHECK( store->collectUploadRanges( ringSlot, 1u, ranges ) == 0u );
    }
}

TEST_CASE( "Decal uploads keep a ring slot dirty until its write is acknowledged", "[decals]" )
{
    constexpr U32 ringLength = 4u;
    constexpr U32 missedSlot = 2u;
    const auto store = std::make_unique<DecalStore>();
    std::array<UploadRange, DecalStore::MAX_UPLOAD_RANGES> ranges{};

    REQUIRE( store->addDefinition( {} ) == 0u );
    const U32 slot = store->addAuthored( PlacementAt( VECTOR3_ZERO ) );
    REQUIRE( slot != INVALID_SLOT );
    for ( U32 ringSlot = 0u; ringSlot < ringLength; ++ringSlot )
    {
        AcknowledgeAll( *store, ringSlot, { ranges.data(), store->collectUploadRanges( ringSlot, 1u, ranges ) } );
    }

    REQUIRE( store->update( slot, PlacementAt( float3( 1.f, 0.f, 0.f ) ) ) );
    for ( U32 ringSlot = 0u; ringSlot < ringLength; ++ringSlot )
    {
        if ( ringSlot == missedSlot )
        {
            // The write failed: collecting alone must not clear anything, however often it is asked
            for ( U32 attempt = 0u; attempt < ringLength + 1u; ++attempt )
            {
                CHECK( store->collectUploadRanges( ringSlot, 1u, ranges ) == 1u );
            }
            continue;
        }
        AcknowledgeAll( *store, ringSlot, { ranges.data(), store->collectUploadRanges( ringSlot, 1u, ranges ) } );
    }

    for ( U32 ringSlot = 0u; ringSlot < ringLength; ++ringSlot )
    {
        CAPTURE( ringSlot );
        CHECK( store->collectUploadRanges( ringSlot, 1u, ranges ) == ( ringSlot == missedSlot ? 1u : 0u ) );
    }

    REQUIRE( store->collectUploadRanges( missedSlot, 1u, ranges ) == 1u );
    AcknowledgeAll( *store, missedSlot, { ranges.data(), 1u } );
    CHECK( store->collectUploadRanges( missedSlot, 1u, ranges ) == 0u );
}

TEST_CASE( "Decal uploads retry only the ranges that were not acknowledged", "[decals]" )
{
    const auto store = std::make_unique<DecalStore>();
    std::array<UploadRange, DecalStore::MAX_UPLOAD_RANGES> ranges{};

    REQUIRE( store->addDefinition( {} ) == 0u );
    for ( U32 i = 0u; i < 8u; ++i )
    {
        REQUIRE( store->addAuthored( PlacementAt( VECTOR3_ZERO ) ) == i );
    }
    AcknowledgeAll( *store, 0u, { ranges.data(), store->collectUploadRanges( 0u, 1u, ranges ) } );

    REQUIRE( store->update( 2u, PlacementAt( VECTOR3_ZERO ) ) );
    REQUIRE( store->update( 6u, PlacementAt( VECTOR3_ZERO ) ) );
    REQUIRE( store->collectUploadRanges( 0u, 1u, ranges ) == 2u );
    CHECK( ranges[0]._offset == 2u * sizeof( RecordGPU ) );
    CHECK( ranges[1]._offset == 6u * sizeof( RecordGPU ) );

    // Only the first range was written
    const UploadRange written = ranges[0];
    const UploadRange failed = ranges[1];
    store->acknowledgeUploadRange( 0u, written );
    REQUIRE( store->collectUploadRanges( 0u, 1u, ranges ) == 1u );
    CHECK( ranges[0]._offset == failed._offset );
    CHECK( ranges[0]._size == failed._size );

    // Other ring slots are untouched by that acknowledgement
    CHECK( store->collectUploadRanges( 1u, 1u, ranges ) > 0u );

    // A range that covers an element only partly acknowledges nothing for it
    store->acknowledgeUploadRange( 0u, { failed._offset, failed._size - 1u } );
    REQUIRE( store->collectUploadRanges( 0u, 1u, ranges ) == 1u );
    CHECK( ranges[0]._offset == failed._offset );
    store->acknowledgeUploadRange( 0u, { failed._offset + 1u, failed._size - 1u } );
    CHECK( store->collectUploadRanges( 0u, 1u, ranges ) == 1u );
    store->acknowledgeUploadRange( 0u, failed );
    CHECK( store->collectUploadRanges( 0u, 1u, ranges ) == 0u );
}

TEST_CASE( "Decal uploads merge adjacent changes and fall back to the whole buffer on overflow", "[decals]" )
{
    const auto store = std::make_unique<DecalStore>();
    REQUIRE( store->addDefinition( {} ) == 0u );
    for ( U32 i = 0u; i < 8u; ++i )
    {
        REQUIRE( store->addAuthored( PlacementAt( VECTOR3_ZERO ) ) == i );
    }

    std::array<UploadRange, 1u> single{};
    REQUIRE( store->collectUploadRanges( 0u, 1u, single ) == 1u );
    // The first upload sends every record and definition, as two runs that one range cannot hold, so the whole buffer goes up
    CHECK( single[0]._offset == 0u );
    CHECK( single[0]._size == DecalStore::BUFFER_BYTES );
    store->acknowledgeUploadRange( 0u, single[0] );
    CHECK( store->collectUploadRanges( 0u, 1u, single ) == 0u );

    REQUIRE( store->update( 2u, PlacementAt( VECTOR3_ZERO ) ) );
    REQUIRE( store->update( 3u, PlacementAt( VECTOR3_ZERO ) ) );
    REQUIRE( store->update( 6u, PlacementAt( VECTOR3_ZERO ) ) );
    std::array<UploadRange, DecalStore::MAX_UPLOAD_RANGES> ranges{};
    REQUIRE( store->collectUploadRanges( 0u, 1u, ranges ) == 2u );
    CHECK( ranges[0]._offset == 2u * sizeof( RecordGPU ) );
    CHECK( ranges[0]._size == 2u * sizeof( RecordGPU ) );
    CHECK( ranges[1]._offset == 6u * sizeof( RecordGPU ) );
    CHECK( ranges[1]._size == sizeof( RecordGPU ) );
}

TEST_CASE( "Decal upload ranges start on the buffer offset alignment", "[decals]" )
{
    for ( const size_t alignment : { size_t{ 16u }, size_t{ 64u }, size_t{ 256u } } )
    {
        CAPTURE( alignment );
        const auto store = std::make_unique<DecalStore>();
        std::array<UploadRange, DecalStore::MAX_UPLOAD_RANGES> ranges{};
        REQUIRE( store->addDefinition( {} ) == 0u );
        REQUIRE( store->addDefinition( {} ) == 1u );
        for ( U32 i = 0u; i < 100u; ++i )
        {
            REQUIRE( store->addAuthored( PlacementAt( VECTOR3_ZERO ) ) == i );
        }
        {
            const U32 initial = store->collectUploadRanges( 0u, alignment, ranges );
            REQUIRE( initial > 0u );
            AcknowledgeAll( *store, 0u, { ranges.data(), initial } );
        }

        // Odd slots and an odd definition start off any alignment above their element size
        REQUIRE( store->update( 85u, PlacementAt( VECTOR3_ZERO ) ) );
        REQUIRE( store->update( 87u, PlacementAt( VECTOR3_ZERO ) ) );
        REQUIRE( store->updateDefinition( 1u, {} ) );
        const U32 count = store->collectUploadRanges( 0u, alignment, ranges );
        REQUIRE( count > 0u );

        size_t previousEnd = 0u;
        for ( U32 i = 0u; i < count; ++i )
        {
            CHECK( ranges[i]._offset % alignment == 0u );
            CHECK( ranges[i]._offset + ranges[i]._size <= DecalStore::BUFFER_BYTES );
            CHECK( ( i == 0u || ranges[i]._offset > previousEnd ) );
            previousEnd = ranges[i]._offset + ranges[i]._size;
        }
        const std::span<const UploadRange> written{ ranges.data(), count };
        CHECK( RangesCover( written, 85u * sizeof( RecordGPU ), sizeof( RecordGPU ) ) );
        CHECK( RangesCover( written, 87u * sizeof( RecordGPU ), sizeof( RecordGPU ) ) );
        CHECK( RangesCover( written, DecalStore::RECORDS_BYTES + sizeof( DefinitionGPU ), sizeof( DefinitionGPU ) ) );
    }
}

TEST_CASE( "Decal view culling rejects decals that are transparent, outside the frustum or past their fade distance", "[decals]" )
{
    const auto store = std::make_unique<DecalStore>();
    CullBuffers buffers{};

    Definition fadesNear{};
    fadesNear._fadeEndDistance = 20.f;
    REQUIRE( store->addDefinition( {} ) == 0u );
    REQUIRE( store->addDefinition( fadesNear ) == 1u );

    const U32 inside = store->addAuthored( PlacementAt( float3( 5.f, 0.f, 0.f ) ) );
    const U32 straddling = store->addAuthored( PlacementAt( float3( 50.4f, 0.f, 0.f ) ) );
    const U32 outside = store->addAuthored( PlacementAt( float3( 60.f, 0.f, 0.f ) ) );
    const U32 tooFar = store->addAuthored( PlacementAt( float3( 0.f, 0.f, 30.f ), 1u ) );
    const U32 closeEnough = store->addAuthored( PlacementAt( float3( 0.f, 0.f, 15.f ), 1u ) );
    Placement transparent = PlacementAt( float3( 5.f, 0.f, 0.f ) );
    transparent._opacity = 0.f;
    REQUIRE( store->addAuthored( transparent ) != INVALID_SLOT );
    DIVIDE_UNUSED( outside );
    DIVIDE_UNUSED( tooFar );

    const ViewCullResult result = store->cullView( BoxCamera( 50.f ), Config::Decals::MAX_VISIBLE_DECALS_PER_VIEW, buffers._scratch, buffers._visible );
    REQUIRE( result._visible == 3u );
    CHECK( result._capped == 0u );

    const std::span<const U32> visible{ buffers._visible.data(), result._visible };
    CHECK( std::ranges::find( visible, inside ) != visible.end() );
    CHECK( std::ranges::find( visible, straddling ) != visible.end() );
    CHECK( std::ranges::find( visible, closeEnough ) != visible.end() );
}

TEST_CASE( "Decal view culling orders by priority then age and keeps the newest when capped", "[decals]" )
{
    const auto store = std::make_unique<DecalStore>();
    CullBuffers buffers{};

    Definition important{};
    important._sortPriority = 10u;
    REQUIRE( store->addDefinition( {} ) == 0u );
    REQUIRE( store->addDefinition( important ) == 1u );

    const U32 first = store->addAuthored( PlacementAt( VECTOR3_ZERO ) );
    const U32 prioritised = store->addAuthored( PlacementAt( VECTOR3_ZERO, 1u ) );
    const U32 second = store->addAuthored( PlacementAt( VECTOR3_ZERO ) );
    const U32 third = store->addAuthored( PlacementAt( VECTOR3_ZERO ) );

    const CameraSnapshot camera = BoxCamera( 50.f );
    ViewCullResult result = store->cullView( camera, Config::Decals::MAX_VISIBLE_DECALS_PER_VIEW, buffers._scratch, buffers._visible );
    REQUIRE( result._visible == 4u );
    CHECK( buffers._visible[0] == first );
    CHECK( buffers._visible[1] == second );
    CHECK( buffers._visible[2] == third );
    CHECK( buffers._visible[3] == prioritised );

    result = store->cullView( camera, 2u, buffers._scratch, buffers._visible );
    REQUIRE( result._visible == 2u );
    CHECK( result._capped == 2u );
    CHECK( buffers._visible[0] == third );
    CHECK( buffers._visible[1] == prioritised );

    // Reusing a freed slot gives the new decal the newest sequence, not the old slot's place
    REQUIRE( store->remove( first ) );
    const U32 reused = store->addAuthored( PlacementAt( VECTOR3_ZERO ) );
    REQUIRE( reused == first );
    result = store->cullView( camera, 2u, buffers._scratch, buffers._visible );
    REQUIRE( result._visible == 2u );
    CHECK( buffers._visible[0] == reused );
    CHECK( buffers._visible[1] == prioritised );
}

TEST_CASE( "Decal view culling is stable for an unchanged store", "[decals]" )
{
    const auto store = std::make_unique<DecalStore>();
    CullBuffers buffers{};
    REQUIRE( store->addDefinition( {} ) == 0u );
    for ( U32 i = 0u; i < 64u; ++i )
    {
        REQUIRE( store->addAuthored( PlacementAt( float3( to_F32( i % 8u ), 0.f, to_F32( i / 8u ) ) ) ) != INVALID_SLOT );
    }
    for ( U32 i = 0u; i < 64u; i += 3u )
    {
        REQUIRE( store->remove( i ) );
    }

    const CameraSnapshot camera = BoxCamera( 50.f );
    const ViewCullResult a = store->cullView( camera, 1024u, buffers._scratch, buffers._visible );
    const std::vector<U32> firstRun( buffers._visible.begin(), buffers._visible.begin() + a._visible );
    const ViewCullResult b = store->cullView( camera, 1024u, buffers._scratch, buffers._visible );
    REQUIRE( a._visible == b._visible );
    CHECK( std::equal( firstRun.begin(), firstRun.end(), buffers._visible.begin() ) );
}

TEST_CASE( "Decal view policy covers every render stage", "[decals]" )
{
    static_assert(to_base( RenderStage::COUNT ) == 5u, "A new render stage needs a decal view policy and a row here");

    constexpr auto planar = static_cast<RenderStagePass::VariantType>( ReflectorType::PLANAR );
    constexpr auto cube = static_cast<RenderStagePass::VariantType>( ReflectorType::CUBE );

    CHECK( StageReceivesDecals( RenderStage::DISPLAY, planar ) );
    CHECK( StageReceivesDecals( RenderStage::REFLECTION, planar ) );
    CHECK_FALSE( StageReceivesDecals( RenderStage::REFLECTION, cube ) );
    CHECK( StageReceivesDecals( RenderStage::REFRACTION, planar ) );
    CHECK_FALSE( StageReceivesDecals( RenderStage::REFRACTION, cube ) );
    CHECK_FALSE( StageReceivesDecals( RenderStage::NODE_PREVIEW, planar ) );
    CHECK_FALSE( StageReceivesDecals( RenderStage::SHADOW, planar ) );

    for ( U8 i = 0u; i < to_base( RenderStage::COUNT ); ++i )
    {
        const RenderStage stage = static_cast<RenderStage>( i );
        CAPTURE( i );
        // A stage that can receive decals must own cluster slices for them
        if ( StageReceivesDecals( stage, planar ) || StageReceivesDecals( stage, cube ) )
        {
            CHECK( StageHasDecalSlices( stage ) );
        }
    }
}

TEST_CASE( "Decal settings resolve into the supported ranges", "[decals]" )
{
    CHECK( ResolveDecalsPerCluster( 0u ) == 1u );
    CHECK( ResolveDecalsPerCluster( 16u ) == 16u );
    CHECK( ResolveDecalsPerCluster( 1000u ) == Config::Decals::MAX_DECALS_PER_CLUSTER );
    CHECK( ResolveVisibleCap( 0u ) == 1u );
    CHECK( ResolveVisibleCap( 300u ) == 300u );
    CHECK( ResolveVisibleCap( 100000u ) == Config::Decals::MAX_VISIBLE_DECALS_PER_VIEW );
}

TEST_CASE( "Decal visible-list write failures skip the view binding", "[decals]" )
{
    LockableBuffer sentinel{};
    ShaderBuffer* const list = reinterpret_cast<ShaderBuffer*>( static_cast<uintptr_t>( 0x1 ) );

    const BufferLock failed{};
    const ViewBinding skipped = BindingAfterVisibleWrite( list, 7u, failed );
    CHECK( skipped._visibleList == nullptr );
    CHECK( skipped._visibleCount == 0u );

    BufferLock stagedSuccess{};
    stagedSuccess._buffer = &sentinel;
    stagedSuccess._range = {};
    const ViewBinding bound = BindingAfterVisibleWrite( list, 7u, stagedSuccess );
    CHECK( bound._visibleList == list );
    CHECK( bound._visibleCount == 7u );
}

namespace
{
    [[nodiscard]] std::string ReadShaderSource( const char* relativePath )
    {
        const FileNameAndPath file = splitPathToNameAndLocation( Paths::Shaders::GLSL::g_GLSLShaderLoc / relativePath );
        std::string source;
        if ( readFile( file._path, file._fileName.c_str(), FileType::BINARY, source ) != FileError::NONE )
        {
            source.clear();
        }
        return source;
    }

    /// Value of "#define NAME <n>u" in source, or -1 when the define is missing
    [[nodiscard]] I64 ShaderDefineValue( const std::string& source, const std::string& name )
    {
        const std::string key = "#define " + name + " ";
        const size_t start = source.find( key );
        if ( start == std::string::npos )
        {
            return -1;
        }
        return std::strtoll( source.c_str() + start + key.size(), nullptr, 10 );
    }
}

TEST_CASE( "Decal channel and blend enums match the shader defines", "[decals][shader]" )
{
    platformInitRunListener::PlatformInit();

    const std::string math = ReadShaderSource( "common/decalMath.cmn" );
    const std::string loop = ReadShaderSource( "fragmentatoms/decals.frag" );
    REQUIRE_FALSE( math.empty() );
    REQUIRE_FALSE( loop.empty() );

    constexpr std::array<std::pair<const char*, Channel>, to_base( Channel::COUNT )> channels
    {{
        { "ALBEDO", Channel::ALBEDO }, { "NORMAL", Channel::NORMAL }, { "ROUGHNESS", Channel::ROUGHNESS },
        { "METALNESS", Channel::METALNESS }, { "OCCLUSION", Channel::OCCLUSION }, { "EMISSIVE", Channel::EMISSIVE }
    }};
    for ( const auto& [name, channel] : channels )
    {
        const std::string define = std::string{ "DECAL_CHANNEL_" } + name;
        INFO( define << " in fragmentatoms/decals.frag" );
        CHECK( ShaderDefineValue( loop, define ) == to_base( channel ) );
    }
    CHECK( ShaderDefineValue( loop, "DECAL_CHANNEL_COUNT" ) == to_base( Channel::COUNT ) );

    constexpr std::array<std::pair<const char*, BlendMode>, to_base( BlendMode::COUNT )> modes
    {{
        { "ALPHA", BlendMode::ALPHA }, { "MULTIPLY", BlendMode::MULTIPLY }, { "ADD", BlendMode::ADD }
    }};
    for ( const auto& [name, mode] : modes )
    {
        const std::string define = std::string{ "DECAL_BLEND_" } + name;
        INFO( define << " in common/decalMath.cmn" );
        CHECK( ShaderDefineValue( math, define ) == to_base( mode ) );
    }
    CHECK( ShaderDefineValue( math, "DECAL_BLEND_COUNT" ) == to_base( BlendMode::COUNT ) );
    CHECK( ShaderDefineValue( loop, "DECAL_NO_LAYER" ) == NO_LAYER );
    CHECK( loop.find( "#define DECAL_PROJECTED_NORMAL (1u << 26u)" ) != std::string::npos );
    static_assert( ( to_U32( DefinitionFlags::PROJECTED_NORMAL ) << 24u ) == ( 1u << 26u ) );
}

TEST_CASE( "Decal definitions round-trip every field through XML", "[decals][serialization]" )
{
    DefinitionAsset saved{};
    saved._name = "not-written";
    saved._textures = { Str<64>{ "colour.png" }, Str<64>{ "normal.png" }, Str<64>{ "surface.png" } };
    saved._sheetColumns = 4u;
    saved._sheetRows = 2u;
    Definition& definition = saved._definition;
    // Binary fractions, so the text round trip is exact
    definition._strengths = { 0.75f, 0.5f, 0.25f, 0.125f, 1.f, 0.0625f };
    definition._blendModes = { BlendMode::MULTIPLY, BlendMode::ALPHA, BlendMode::ADD, BlendMode::MULTIPLY, BlendMode::ADD, BlendMode::ALPHA };
    definition._angleFadeStart = 45.f;
    definition._angleFadeEnd = 75.f;
    definition._fadeStartDistance = 10.f;
    definition._fadeEndDistance = 30.f;
    definition._parallaxScale = 0.0625f;
    definition._parallaxDistance = 20.f;
    definition._parallaxMinSteps = 4u;
    definition._parallaxMaxSteps = 16u;
    definition._sortPriority = 7u;
    definition._projectsOntoMask = 0x5u;
    definition._flags = DefinitionFlags::SELF_SHADOW | DefinitionFlags::PROJECTED_NORMAL;

    XML::Document tree;
    const XML::Node root = tree.root().appendChild( "decal" );
    SaveDefinitionXML( saved, root );
    CHECK( root.child( "version" ).tryValue<U32>() == DEFINITION_XML_VERSION );

    DefinitionAsset loaded{};
    string errors;
    CHECK( LoadDefinitionXML( root, loaded, &errors ) );
    CHECK( errors.empty() );
    // The name is the descriptor's file name, not part of its contents
    CHECK( loaded._name.empty() );
    for ( U8 i = 0u; i < to_base( TextureArray::COUNT ); ++i )
    {
        INFO( "texture " << Decals::Names::textureArray[i] );
        CHECK( std::string_view{ loaded._textures[i] } == std::string_view{ saved._textures[i] } );
    }
    CHECK( loaded._sheetColumns == 4u );
    CHECK( loaded._sheetRows == 2u );

    const Definition& read = loaded._definition;
    CHECK( read._strengths == definition._strengths );
    CHECK( read._blendModes == definition._blendModes );
    CHECK( read._angleFadeStart.value == 45.f );
    CHECK( read._angleFadeEnd.value == 75.f );
    CHECK( read._fadeStartDistance == 10.f );
    CHECK( read._fadeEndDistance == 30.f );
    CHECK( read._parallaxScale == 0.0625f );
    CHECK( read._parallaxDistance == 20.f );
    CHECK( read._parallaxMinSteps == 4u );
    CHECK( read._parallaxMaxSteps == 16u );
    CHECK( read._sortPriority == 7u );
    CHECK( read._projectsOntoMask == 0x5u );
    CHECK( ( read._flags & DefinitionFlags::PROJECTED_NORMAL ) != 0u );
    CHECK( ( read._flags & DefinitionFlags::SELF_SHADOW ) != 0u );
    // A parallax scale turns on the height march
    CHECK( ( read._flags & DefinitionFlags::HAS_HEIGHT ) != 0u );

    root.child( "parallax" ).setAttribute( "selfShadow", false );
    CHECK( LoadDefinitionXML( root, loaded, &errors ) );
    CHECK( ( read._flags & DefinitionFlags::SELF_SHADOW ) == 0u );

    // Saving over an existing tree clears the flag again
    saved._definition._flags = 0u;
    SaveDefinitionXML( saved, root );
    DefinitionAsset cleared{};
    CHECK( LoadDefinitionXML( root, cleared ) );
    CHECK( ( cleared._definition._flags & DefinitionFlags::PROJECTED_NORMAL ) == 0u );

    // Layers are assigned by the pool, never read from a descriptor
    CHECK( read._colourLayer == NO_LAYER );
    CHECK( read._normalLayer == NO_LAYER );
    CHECK( read._surfaceLayer == NO_LAYER );

    // An empty descriptor is valid and keeps every default
    XML::Document emptyTree;
    DefinitionAsset fromEmpty{};
    CHECK( LoadDefinitionXML( emptyTree.root().appendChild( "decal" ), fromEmpty ) );
    const DefinitionAsset defaults{};
    CHECK( fromEmpty._sheetColumns == defaults._sheetColumns );
    CHECK( fromEmpty._definition._strengths == defaults._definition._strengths );
    CHECK( fromEmpty._definition._angleFadeEnd.value == defaults._definition._angleFadeEnd.value );
    CHECK( fromEmpty._definition._flags == 0u );
}

TEST_CASE( "Decal definition XML keeps defaults for invalid values and reports them", "[decals][serialization]" )
{
    XML::Document tree;
    const XML::Node root = tree.root().appendChild( "decal" );
    root.ensureChild( "version" ).setValue( DEFINITION_XML_VERSION + 1u );
    const XML::Node sheet = root.ensureChild( "sheet" );
    sheet.setAttribute( "columns", 0u );
    sheet.setAttribute( "rows", 2u );
    const XML::Node channels = root.ensureChild( "channels" );
    channels.ensureChild( "albedo" ).setAttribute( "strength", 1.5f );
    channels.ensureChild( "normal" ).setAttribute( "blend", std::string_view{ "MULTIPLY" } );
    channels.ensureChild( "normal" ).setAttribute( "projected", std::string_view{ "maybe" } );
    channels.ensureChild( "roughness" ).setAttribute( "blend", std::string_view{ "SCREEN" } );
    channels.ensureChild( "metalness" ).setAttribute( "strength", std::string_view{ "shiny" } );
    const XML::Node angleFade = root.ensureChild( "angleFade" );
    angleFade.setAttribute( "start", 80.f );
    angleFade.setAttribute( "end", 60.f );
    const XML::Node distanceFade = root.ensureChild( "distanceFade" );
    distanceFade.setAttribute( "start", 10.f );
    distanceFade.setAttribute( "end", 5.f );
    const XML::Node parallax = root.ensureChild( "parallax" );
    parallax.setAttribute( "scale", 0.25f );
    parallax.setAttribute( "minSteps", 0u );
    parallax.setAttribute( "selfShadow", "maybe" );
    root.ensureChild( "sortPriority" ).setValue( 300u );
    root.ensureChild( "projectsOnto" ).setValue( 256u );

    DefinitionAsset loaded{};
    string errors;
    CHECK_FALSE( LoadDefinitionXML( root, loaded, &errors ) );
    CHECK( errors.find( "<parallax> attribute 'selfShadow' has an invalid value" ) != string::npos );
    for ( const char* element : { "version", "sheet", "albedo", "normal", "roughness", "metalness", "projected", "angleFade", "distanceFade", "parallax", "sortPriority", "projectsOnto" } )
    {
        INFO( "error for <" << element << "> in: " << errors );
        CHECK( errors.find( element ) != string::npos );
    }

    const DefinitionAsset defaults{};
    CHECK( loaded._sheetColumns == defaults._sheetColumns );
    CHECK( loaded._sheetRows == defaults._sheetRows );
    CHECK( loaded._definition._strengths == defaults._definition._strengths );
    CHECK( loaded._definition._blendModes == defaults._definition._blendModes );
    CHECK( loaded._definition._angleFadeStart.value == defaults._definition._angleFadeStart.value );
    CHECK( loaded._definition._angleFadeEnd.value == defaults._definition._angleFadeEnd.value );
    CHECK( loaded._definition._fadeStartDistance == defaults._definition._fadeStartDistance );
    CHECK( loaded._definition._fadeEndDistance == defaults._definition._fadeEndDistance );
    // An invalid parallax group keeps its whole default, so the scale does not turn on the height march
    CHECK( loaded._definition._parallaxScale == defaults._definition._parallaxScale );
    CHECK( loaded._definition._parallaxMinSteps == defaults._definition._parallaxMinSteps );
    CHECK( loaded._definition._flags == 0u );
    CHECK( loaded._definition._sortPriority == defaults._definition._sortPriority );
    CHECK( loaded._definition._projectsOntoMask == defaults._definition._projectsOntoMask );

    // The result does not depend on whether the caller collects the errors
    DefinitionAsset unreported{};
    CHECK_FALSE( LoadDefinitionXML( root, unreported ) );
}

TEST_CASE( "Decal sheet variants number cells left to right from the top row", "[decals]" )
{
    const auto check = []( const float4& actual, const float4& expected )
    {
        CHECK( actual.x == expected.x );
        CHECK( actual.y == expected.y );
        CHECK( actual.z == expected.z );
        CHECK( actual.w == expected.w );
    };

    check( SheetCellUVScaleOffset( 1u, 1u, 0u ), { 1.f, 1.f, 0.f, 0.f } );
    // V grows upwards, so the top row of a 4 x 2 sheet starts at v = 0.5
    check( SheetCellUVScaleOffset( 4u, 2u, 0u ), { 0.25f, 0.5f, 0.f, 0.5f } );
    check( SheetCellUVScaleOffset( 4u, 2u, 3u ), { 0.25f, 0.5f, 0.75f, 0.5f } );
    check( SheetCellUVScaleOffset( 4u, 2u, 5u ), { 0.25f, 0.5f, 0.25f, 0.f } );
    // Variants past the last cell wrap around
    check( SheetCellUVScaleOffset( 4u, 2u, 13u ), SheetCellUVScaleOffset( 4u, 2u, 5u ) );
    // A sheet without cells is one cell
    check( SheetCellUVScaleOffset( 0u, 0u, 3u ), { 1.f, 1.f, 0.f, 0.f } );
}

TEST_CASE( "Decal textures share layers by file and stop at the array layer cap", "[decals]" )
{
    constexpr U8 colour = to_base( TextureArray::COLOUR );
    constexpr U8 normal = to_base( TextureArray::NORMAL );
    constexpr U8 surface = to_base( TextureArray::SURFACE );

    std::array<DefinitionAsset, 3> assets{};
    assets[0]._textures = { Str<64>{ "blood.png" }, Str<64>{ "blood_n.png" }, Str<64>{} };
    assets[1]._textures = { Str<64>{ "holes.png" }, Str<64>{ "holes_n.png" }, Str<64>{ "holes_s.png" } };
    assets[2]._textures = { Str<64>{ "blood.png" }, Str<64>{}, Str<64>{ "holes_s.png" } };
    assets[2]._definition._normalLayer = 9u;

    LayerFiles files{};
    files[colour].push_back( Str<64>{ "stale.png" } );
    CHECK( AssignTextureLayers( assets, files ) == 0u );

    REQUIRE( files[colour].size() == 2u );
    CHECK( std::string_view{ files[colour][0] } == "blood.png" );
    CHECK( std::string_view{ files[colour][1] } == "holes.png" );
    CHECK( files[normal].size() == 2u );
    CHECK( files[surface].size() == 1u );

    CHECK( assets[0]._definition._colourLayer == 0u );
    CHECK( assets[1]._definition._colourLayer == 1u );
    CHECK( assets[2]._definition._colourLayer == 0u );
    CHECK( assets[0]._definition._normalLayer == 0u );
    CHECK( assets[1]._definition._normalLayer == 1u );
    CHECK( assets[2]._definition._normalLayer == NO_LAYER );
    CHECK( assets[0]._definition._surfaceLayer == NO_LAYER );
    CHECK( assets[1]._definition._surfaceLayer == 0u );
    CHECK( assets[2]._definition._surfaceLayer == 0u );

    vector<DefinitionAsset> many( Config::Decals::MAX_ARRAY_LAYERS + 2u );
    for ( size_t i = 0u; i < many.size(); ++i )
    {
        many[i]._textures[colour] = Str<64>{ Util::StringFormat( "colour_{}.png", i ) };
    }
    CHECK( AssignTextureLayers( many, files ) == 2u );
    CHECK( files[colour].size() == Config::Decals::MAX_ARRAY_LAYERS );
    CHECK( many[Config::Decals::MAX_ARRAY_LAYERS - 1u]._definition._colourLayer == Config::Decals::MAX_ARRAY_LAYERS - 1u );
    CHECK( many[Config::Decals::MAX_ARRAY_LAYERS]._definition._colourLayer == NO_LAYER );
    CHECK( many.back()._definition._colourLayer == NO_LAYER );
}

TEST_CASE( "Decal definitions appended after a load keep the earlier definitions' layers", "[decals]" )
{
    // The editor adds definitions after the loaded ones and rebuilds the arrays; loaded definitions keep their store
    // entries, and after a failed rebuild their layers must still index the arrays that were kept
    constexpr U8 COLOUR = to_base( TextureArray::COLOUR );
    constexpr U8 NORMAL = to_base( TextureArray::NORMAL );

    vector<DefinitionAsset> loaded( 3u );
    loaded[0]._textures = { Str<64>{ "blood.png" }, Str<64>{ "blood_n.png" }, Str<64>{} };
    loaded[1]._textures = { Str<64>{ "holes.png" }, Str<64>{}, Str<64>{ "holes_s.png" } };
    loaded[2]._textures = { Str<64>{ "checker.png" }, Str<64>{ "blood_n.png" }, Str<64>{} };

    LayerFiles loadedFiles{};
    CHECK( AssignTextureLayers( loaded, loadedFiles ) == 0u );

    vector<DefinitionAsset> appended = loaded;

    appended.emplace_back()._textures = { Str<64>{ "scorch.png" }, Str<64>{ "holes_n.png" }, Str<64>{} };
    appended.emplace_back()._textures = { Str<64>{ "holes.png" }, Str<64>{ "blood_n.png" }, Str<64>{ "holes_s.png" } };

    LayerFiles appendedFiles{};
    CHECK( AssignTextureLayers( appended, appendedFiles ) == 0u );

    for ( size_t i = 0u; i < loaded.size(); ++i )
    {
        INFO( "definition " << i );
        CHECK( appended[i]._definition._colourLayer == loaded[i]._definition._colourLayer );
        CHECK( appended[i]._definition._normalLayer == loaded[i]._definition._normalLayer );
        CHECK( appended[i]._definition._surfaceLayer == loaded[i]._definition._surfaceLayer );
    }
    for ( U8 array = 0u; array < to_base( TextureArray::COUNT ); ++array )
    {
        INFO( "array " << to_U32( array ) );
        REQUIRE( appendedFiles[array].size() >= loadedFiles[array].size() );
        for ( size_t layer = 0u; layer < loadedFiles[array].size(); ++layer )
        {
            CHECK( std::string_view{ appendedFiles[array][layer] } == std::string_view{ loadedFiles[array][layer] } );
        }
    }

    // New textures take new layers; textures already loaded keep theirs
    CHECK( appended[3]._definition._colourLayer == loadedFiles[COLOUR].size() );
    CHECK( appended[3]._definition._normalLayer == loadedFiles[NORMAL].size() );
    CHECK( appended[4]._definition._colourLayer == loaded[1]._definition._colourLayer );
    CHECK( appended[4]._definition._normalLayer == loaded[0]._definition._normalLayer );
    CHECK( appended[4]._definition._surfaceLayer == loaded[1]._definition._surfaceLayer );
}

TEST_CASE( "Decal component fields round-trip through scene XML", "[decals][serialization]" )
{
    platformInitRunListener::PlatformInit();
    Application app;
    PlatformContext context{ app };
    EditorComponent component{ context, ComponentType::DECAL, "DECAL" };

    DecalSettings settings{};
    U32 changes = 0u;
    U32 definitionChanges = 0u;
    DecalComponent::RegisterFields( component, settings, [&]( const bool definitionChanged )
    {
        ++changes;
        definitionChanges += definitionChanged ? 1u : 0u;
    } );

    REQUIRE( settings.definitionName( "greybox_bullet_holes" ) );
    REQUIRE( settings.size( { 1.5f, 0.75f, 0.25f } ) );
    REQUIRE( settings.tint( { 0.5f, 0.25f, 1.f } ) );
    REQUIRE( settings.opacity( 0.75f ) );
    REQUIRE( settings.variant( 13u ) );

    XML::Document tree;
    Attorney::EditorComponentTestAccess::Save( component, tree.root() );
    const XML::Node saved = tree.root().child( "DECAL" );
    REQUIRE( saved );
    CHECK( saved.child( "Definition" ).text() == "greybox_bullet_holes" );
    for ( const char* field : { "Size", "Tint", "Opacity", "Variant" } )
    {
        INFO( "field " << field );
        CHECK( saved.child( field ) );
    }

    settings = DecalSettings{};
    Attorney::EditorComponentTestAccess::Load( component, tree.root() );
    CHECK( std::string_view{ settings.definitionName() } == "greybox_bullet_holes" );
    CHECK( settings.size() == float3( 1.5f, 0.75f, 0.25f ) );
    CHECK( settings.tint() == FColour3( 0.5f, 0.25f, 1.f ) );
    CHECK( settings.opacity() == 0.75f );
    CHECK( settings.variant() == 13u );
    CHECK( changes == 5u );
    CHECK( definitionChanges == 1u );

    // Loading the same values again changes nothing, so the component does not re-register
    Attorney::EditorComponentTestAccess::Load( component, tree.root() );
    CHECK( changes == 5u );
}

TEST_CASE( "A decal that is switched off stays off after a save and load", "[decals][serialization]" )
{
    platformInitRunListener::PlatformInit();
    Application app;
    PlatformContext context{ app };
    DecalComponent decal{ nullptr, context };

    XML::Document tree;
    decal.enabled( false );
    decal.saveToXML( tree.root() );
    decal.enabled( true );
    decal.loadFromXML( tree.root() );
    CHECK_FALSE( decal.enabled() );
}

TEST_CASE( "Decal component settings reject sizes and colours a box cannot use", "[decals]" )
{
    DecalSettings settings{};
    const float3 size = settings.size();
    CHECK_FALSE( settings.size( { 0.f, 1.f, 1.f } ) );
    CHECK_FALSE( settings.size( { 1.f, -1.f, 1.f } ) );
    CHECK_FALSE( settings.size( { 1.f, 1.f, std::numeric_limits<F32>::infinity() } ) );
    CHECK( settings.size() == size );

    // Finite sizes outside the authored range clamp to it
    CHECK( settings.size( { 1e30f, 0.0001f, 2.f } ) );
    CHECK( settings.size() == float3( Config::Decals::MAX_AUTHORED_SIZE, Config::Decals::MIN_AUTHORED_SIZE, 2.f ) );

    CHECK_FALSE( settings.tint( { std::numeric_limits<F32>::quiet_NaN(), 1.f, 1.f } ) );
    CHECK( settings.tint() == FColour3( 1.f ) );
    // Tint multiplies albedo, so channels clamp to [0, 1]
    CHECK( settings.tint( { -1.f, 0.5f, 7.f } ) );
    CHECK( settings.tint() == FColour3( 0.f, 0.5f, 1.f ) );

    // Out-of-range opacities clamp, so one that clamps to the current value changes nothing
    CHECK_FALSE( settings.opacity( 2.f ) );
    CHECK( settings.opacity( -1.f ) );
    CHECK( settings.opacity() == 0.f );
    CHECK( settings.opacity( 2.f ) );
    CHECK( settings.opacity() == 1.f );
    CHECK_FALSE( settings.opacity( std::numeric_limits<F32>::quiet_NaN() ) );
    CHECK( settings.opacity() == 1.f );
}

TEST_CASE( "A decal without a definition name asks the pool for nothing", "[decals]" )
{
    struct DecalEntity final : ECS::Entity<DecalEntity>
    {
    };

    platformInitRunListener::PlatformInit();
    Application     app{};
    PlatformContext context{ app };
    ECS::ECSEngine  engine{};
    DecalSystem     system{ engine };
    vector<Str<64>> names;

    const auto addDecal = [&engine, &context]( const std::string_view definition )
    {
        const ECS::EntityId   entity = engine.GetEntityManager()->CreateEntity<DecalEntity>();
        SceneGraphNode* const noNode = nullptr;
        engine.GetComponentManager()->AddComponent<DecalComponent>( entity, noNode, context )->definitionName( definition );
    };

    addDecal( "" );
    system.collectDefinitionNames( names );
    CHECK( names.empty() );

    addDecal( "blood" );
    addDecal( "" );
    addDecal( "a" );
    addDecal( "blood" );
    system.collectDefinitionNames( names );
    REQUIRE( names.size() == 2u );
    CHECK( names[0] == "a" );
    CHECK( names[1] == "blood" );
}

TEST_CASE( "Decal definition catalogue lists descriptor names sorted and once", "[decals]" )
{
    const std::array<ResourcePath, 8> files
    {
        ResourcePath{ "blood.xml" },
        ResourcePath{ "bullet_holes.xml" },
        ResourcePath{ "blood.xml" },
        ResourcePath{ "notes.txt" },
        // The loader opens "<name>.xml", so other spellings of the extension never load
        ResourcePath{ "UPPER.XML" },
        ResourcePath{ ".xml" },
        ResourcePath{ "checker.xml.bak" },
        ResourcePath{ "a.xml" }
    };

    platformInitRunListener::PlatformInit();
    Application           app{};
    PlatformContext       context{ app };
    DecalDefinitionPicker picker{};
    DecalComponent        component{ nullptr, context };
    const std::array      components{ &component };
    component.definitionName( "typed" );
    picker.setFiles( files );
    picker.sync( components, 1u );

    auto&      fields = component.editorComponent().fields();
    const auto entry  = eastl::find_if( fields.begin(), fields.end(), []( const EditorComponentField& field )
    {
        return field._type == EditorComponentFieldType::DROPDOWN_TYPE;
    } );
    REQUIRE( entry != fields.end() );
    REQUIRE( entry->_range.y == 3.f );
    CHECK( std::string_view{ entry->getDisplayName( 0u ) } == "a" );
    CHECK( std::string_view{ entry->getDisplayName( 1u ) } == "blood" );
    CHECK( std::string_view{ entry->getDisplayName( 2u ) } == "bullet_holes" );

    EditorComponentField::UndoSetter undo{};
    const auto registerUndo = [&entry, &undo]( const U32 previous, const U32 selected )
    {
        undo = entry->_undoDataSetterFactory( &previous, &selected );
    };

    SECTION( "Browsing and reselecting a definition leave the scene and undo history clean" )
    {
        component.definitionName( "blood" );
        const U32 current = entry->get<U32>();
        CHECK_FALSE( ApplyDropdownSelection( *entry, current, std::nullopt, registerUndo ) );
        CHECK_FALSE( ApplyDropdownSelection( *entry, current, current, registerUndo ) );
        CHECK_FALSE( undo );
        CHECK( component.settings().definitionName() == "blood" );
    }

    SECTION( "Rescan notifies the component without reporting a scene edit" )
    {
        const auto button = eastl::find_if( fields.begin(), fields.end(), []( const EditorComponentField& field )
        {
            return field._type == EditorComponentFieldType::BUTTON;
        } );
        REQUIRE( button != fields.end() );

        EditorComponent& editor = component.editorComponent();
        const std::array synthetic{ ResourcePath{ "test_picker_rescan_only.xml" } };
        picker.setFiles( synthetic );
        picker.sync( components, 1u );
        component.definitionName( "test_picker_rescan_only" );
        REQUIRE( entry->get<U32>() == 0u );
        CHECK_FALSE( Attorney::EditorComponentTestAccess::Notify( editor, *button ) );
        picker.sync( components, 1u );
        CHECK( entry->get<U32>() == to_U32( entry->_range.count ) );
        CHECK( component.settings().definitionName() == "test_picker_rescan_only" );
    }

    SECTION( "Ordinary action buttons still notify and report scene edits" )
    {
        U32             notifications = 0u;
        EditorComponent editor{ context, ComponentType::DECAL, "Action" };
        editor.onChangedCbk( [&notifications]( const std::string_view )
        {
            ++notifications;
        } );
        EditorComponentField ordinaryButton{};
        ordinaryButton._type      = EditorComponentFieldType::BUTTON;
        ordinaryButton._serialise = false;
        CHECK( Attorney::EditorComponentTestAccess::Notify( editor, ordinaryButton ) );
        CHECK( notifications == 1u );
    }

    SECTION( "Undo and redo use names after a rescan moves the selected entry" )
    {
        const U32 previous = entry->get<U32>();
        const U32 selected = 1u;
        REQUIRE( previous == 3u );
        REQUIRE( ApplyDropdownSelection( *entry, previous, selected, registerUndo ) );
        REQUIRE( undo );
        CHECK( Attorney::EditorComponentTestAccess::Notify( component.editorComponent(), *entry ) );
        CHECK( component.settings().definitionName() == "blood" );

        const std::array rescanned{ ResourcePath{ "blood.xml" }, ResourcePath{ "other.xml" } };
        picker.setFiles( rescanned );
        picker.sync( components, 1u );
        REQUIRE( entry->_range.y == 2.f );
        CHECK( entry->get<U32>() == 0u );
        undo( &previous );
        CHECK( component.settings().definitionName() == "typed" );
        undo( &selected );
        CHECK( component.settings().definitionName() == "blood" );
    }
}

TEST_CASE( "Decal definition XML rejects texture paths and non-finite numbers", "[decals][serialization]" )
{
    CHECK( IsDecalAssetName( "greybox_blood" ) );
    CHECK( IsDecalAssetName( "holes.v2.png" ) );
    for ( const std::string_view name : { std::string_view{}, std::string_view{ "." }, std::string_view{ ".." }, std::string_view{ "../outside.png" }, std::string_view{ "sub/file.png" }, std::string_view{ "sub\\file.png" }, std::string_view{ "C:file.png" }, PLACEHOLDER_TEXTURE_MARKER } )
    {
        INFO( "name: " << name );
        CHECK_FALSE( IsDecalAssetName( name ) );
    }

    XML::Document tree;
    const XML::Node root = tree.root().appendChild( "decal" );
    root.ensureChild( "textures" ).setAttribute( "colour", std::string_view{ "../escape.png" } );
    const XML::Node parallax = root.ensureChild( "parallax" );
    parallax.setAttribute( "scale", std::string_view{ "inf" } );
    const XML::Node distanceFade = root.ensureChild( "distanceFade" );
    distanceFade.setAttribute( "end", std::string_view{ "inf" } );

    DefinitionAsset loaded{};
    string errors;
    CHECK_FALSE( LoadDefinitionXML( root, loaded, &errors ) );
    for ( const char* element : { "textures", "parallax", "distanceFade" } )
    {
        INFO( "error for <" << element << "> in: " << errors );
        CHECK( errors.find( element ) != string::npos );
    }

    const DefinitionAsset defaults{};
    CHECK( loaded._definition._parallaxScale == defaults._definition._parallaxScale );
    CHECK( loaded._definition._fadeEndDistance == defaults._definition._fadeEndDistance );
}

namespace
{
    struct PathNode
    {
        std::string_view _name;
        const PathNode* _parent{ nullptr };

        [[nodiscard]] const PathNode* parent() const noexcept { return _parent; }
        [[nodiscard]] std::string_view name() const noexcept { return _name; }
    };
}

TEST_CASE( "Authored decals register in name-path order with parents first", "[decals][ecs]" )
{
    const PathNode root{ "ROOT", nullptr };
    const PathNode a{ "A", &root };
    const PathNode b{ "B", &root };
    const PathNode aZ{ "Z", &a };
    const PathNode aZQ{ "Q", &aZ };
    const PathNode bA{ "A", &b };
    const PathNode duplicate1{ "D", &root };
    const PathNode duplicate2{ "D", &root };

    const auto less = []( const PathNode* lhs, const PathNode* rhs ) { return RegistrationOrderLess( lhs, rhs ); };

    CHECK( less( &a, &b ) );
    CHECK( less( &root, &a ) );
    CHECK( less( &a, &aZ ) );
    // The first differing path element decides, not depth or the leaf name
    CHECK( less( &aZQ, &b ) );
    CHECK( less( &aZ, &bA ) );
    CHECK_FALSE( less( &bA, &aZ ) );
    // Different nodes with equal paths compare equal
    CHECK_FALSE( less( &duplicate1, &duplicate2 ) );
    CHECK_FALSE( less( &duplicate2, &duplicate1 ) );
    CHECK_FALSE( less( &a, &a ) );

    std::vector<const PathNode*> nodes{ &bA, &aZQ, &b, &root, &aZ, &a };
    std::sort( nodes.begin(), nodes.end(), less );
    CHECK( nodes == std::vector<const PathNode*>{ &root, &a, &aZ, &aZQ, &b, &bA } );
}

TEST_CASE( "Material decal masks default per skinning mode until set explicitly", "[decals]" )
{
    Material::Properties properties{};
    CHECK( properties.decalLayerMask() == Config::Decals::DEFAULT_LAYER_MASK );

    properties.skinningMode( SkinningMode::MATRIX );
    CHECK( properties.decalLayerMask() == 0u );
    properties.skinningMode( SkinningMode::COUNT );
    CHECK( properties.decalLayerMask() == Config::Decals::DEFAULT_LAYER_MASK );

    properties.decalLayerMask( 0x5u );
    properties.skinningMode( SkinningMode::MATRIX );
    CHECK( properties.decalLayerMask() == 0x5u );
}

TEST_CASE( "Decals reach solid vegetation only if their definition asks for it", "[decals]" )
{
    CHECK( VegetationDecalLayerMask( false, std::nullopt ) == Config::Decals::VEGETATION_LAYER_MASK );
    CHECK( VegetationDecalLayerMask( false, U8{ 5u } ) == 5u );
    CHECK( VegetationDecalLayerMask( false, U8{ 0u } ) == 0u );
    CHECK( VegetationDecalLayerMask( true, std::nullopt ) == 0u );
    CHECK( VegetationDecalLayerMask( true, U8{ 5u } ) == 0u );
    CHECK( ( DefinitionAsset{}._definition._projectsOntoMask & Config::Decals::VEGETATION_LAYER_MASK ) == 0u );
    CHECK( ( Material::Properties{}.decalLayerMask() & Config::Decals::VEGETATION_LAYER_MASK ) == 0u );
}

TEST_CASE( "Material XML keeps inherited decal masks inherited", "[decals]" )
{
    Material inherited{ ResourceDescriptor<Material>{ "decal-mask-inherited-xml-test" } };
    XML::Document tree;
    const XML::Node savedInherited = tree.root().appendChild( "Material" );
    savedInherited.ensureChild( "decalLayerMask" ).setValue( 0x3u );
    inherited.saveToXML( savedInherited );
    CHECK_FALSE( savedInherited.child( "decalLayerMask" ) );

    Material skinned{ ResourceDescriptor<Material>{ "decal-mask-skinned-load-test" } };
    skinned.loadFromXML( savedInherited );
    skinned.properties().skinningMode( SkinningMode::MATRIX );
    CHECK( skinned.properties().decalLayerMask() == 0u );

    Material authored{ ResourceDescriptor<Material>{ "decal-mask-authored-xml-test" } };
    authored.properties().decalLayerMask( Config::Decals::DEFAULT_LAYER_MASK );
    const XML::Node savedAuthored = tree.root().appendChild( "Material" );
    authored.saveToXML( savedAuthored );
    CHECK( savedAuthored.child( "decalLayerMask" ).value( 0u ) == Config::Decals::DEFAULT_LAYER_MASK );

    Material skinnedOptIn{ ResourceDescriptor<Material>{ "decal-mask-opt-in-load-test" } };
    skinnedOptIn.loadFromXML( savedAuthored );
    skinnedOptIn.properties().skinningMode( SkinningMode::MATRIX );
    CHECK( skinnedOptIn.properties().decalLayerMask() == Config::Decals::DEFAULT_LAYER_MASK );
}

TEST_CASE( "Restoring material XML returns an absent decal mask to inherited, patching keeps it", "[decals]" )
{
    XML::Document tree;
    const XML::Node inheritedState = tree.root().appendChild( "Material" );
    {
        // The saved state carries the skinning mode, so a skinned source keeps the inherited mask at 0
        Material saved{ ResourceDescriptor<Material>{ "decal-mask-restore-source" } };
        saved.properties().skinningMode( SkinningMode::MATRIX );
        saved.saveToXML( inheritedState );
    }
    REQUIRE_FALSE( inheritedState.child( "decalLayerMask" ) );

    Material restored{ ResourceDescriptor<Material>{ "decal-mask-restore-target" } };
    restored.properties().skinningMode( SkinningMode::MATRIX );
    restored.properties().decalLayerMask( 0x4u );
    restored.restoreFromXML( inheritedState );
    CHECK_FALSE( restored.properties().decalLayerMaskAuthored() );
    CHECK( restored.properties().decalLayerMask() == 0u );

    Material patched{ ResourceDescriptor<Material>{ "decal-mask-patch-target" } };
    patched.properties().skinningMode( SkinningMode::MATRIX );
    patched.properties().decalLayerMask( 0x4u );
    patched.loadFromXML( inheritedState );
    CHECK( patched.properties().decalLayerMaskAuthored() );
    CHECK( patched.properties().decalLayerMask() == 0x4u );

    patched.properties().inheritDecalLayerMask();
    CHECK_FALSE( patched.properties().decalLayerMaskAuthored() );
    CHECK( patched.properties().decalLayerMask() == 0u );
}

} // namespace DecalTests
