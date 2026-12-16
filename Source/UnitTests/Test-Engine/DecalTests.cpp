// Copyright (c) 2026 DIVIDE-Studio
#include "UnitTests/unitTestCommon.h"

#include "Rendering/Decals/Headers/DecalPool.h"
#include "Rendering/Decals/Headers/DecalStore.h"
#include "Rendering/Decals/Headers/DecalPlaceholders.h"
#include "Geometry/Material/Headers/Material.h"
#include "Platform/File/Headers/FileManagement.h"
#include "Rendering/Camera/Headers/CameraSnapshot.h"
#include "Utility/Headers/XMLNode.h"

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
    placement._spawnTimeMS = 1234.f;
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
    CHECK( std::bit_cast<F32>( record._packed.x ) == 1234.f );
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

TEST_CASE( "Decal view culling rejects decals outside the frustum and past their fade distance", "[decals]" )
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
}

TEST_CASE( "Decal placeholder layers are deterministic, visible and well formed", "[decals]" )
{
    constexpr U16 size = 32u;
    constexpr size_t bytes = to_size( size ) * size * 4u;

    for ( U8 i = 0u; i < to_base( PlaceholderLayer::COUNT ); ++i )
    {
        const PlaceholderLayer layer = static_cast<PlaceholderLayer>( i );
        INFO( "placeholder layer " << Decals::Names::placeholderLayer[i] );

        std::vector<U8> colour( bytes ), normal( bytes ), surface( bytes );
        REQUIRE( GeneratePlaceholderLayer( layer, size, { colour, normal, surface } ) );

        std::vector<U8> colourAgain( bytes ), normalAgain( bytes ), surfaceAgain( bytes );
        REQUIRE( GeneratePlaceholderLayer( layer, size, { colourAgain, normalAgain, surfaceAgain } ) );
        CHECK( colour == colourAgain );
        CHECK( normal == normalAgain );
        CHECK( surface == surfaceAgain );

        size_t opaqueTexels = 0u;
        bool normalsFacingOut = true;
        for ( size_t texel = 0u; texel < bytes; texel += 4u )
        {
            opaqueTexels += colour[texel + 3u] > 128u ? 1u : 0u;
            const F32 x = normal[texel + 0u] / 127.5f - 1.f;
            const F32 y = normal[texel + 1u] / 127.5f - 1.f;
            normalsFacingOut = normalsFacingOut && x * x + y * y < 1.01f;
        }
        CHECK( opaqueTexels > 0u );
        CHECK( normalsFacingOut );
    }

    std::vector<U8> small( 16u );
    CHECK_FALSE( GeneratePlaceholderLayer( PlaceholderLayer::SPLAT, size, { small, small, small } ) );
    std::vector<U8> enough( bytes );
    CHECK_FALSE( GeneratePlaceholderLayer( PlaceholderLayer::COUNT, size, { enough, enough, enough } ) );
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
