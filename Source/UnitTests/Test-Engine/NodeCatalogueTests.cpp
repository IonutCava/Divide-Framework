// Copyright (c) 2026 DIVIDE-Studio

#include "UnitTests/unitTestCommon.h"

#include "Dynamics/Entities/Particles/Headers/ParticleEmitterSettings.h"
#include "Editor/Headers/NodeCatalogue.h"
#include "Platform/File/Headers/FileManagement.h"
#include "Scenes/Headers/SceneState.h"
#include "Utility/Headers/XMLParser.h"

namespace Divide
{
    namespace
    {
        template<typename Predicate>
        [[nodiscard]] bool AnyKind( const Predicate& predicate )
        {
            for ( U8 i = 0u; i < to_base( NodeKind::COUNT ); ++i )
            {
                if ( predicate( GetNodeKindInfo( static_cast<NodeKind>( i ) ) ) )
                {
                    return true;
                }
            }
            return false;
        }

        [[nodiscard]] ResourcePath TemplatePath( const NodeKindInfo& info )
        {
            return Paths::g_nodeTemplatesLocation / (string{ info._templateName } + ".xml");
        }
    }

    TEST_CASE( "The Add menu offers every scene node type", "[editor][node_catalogue]" )
    {
        constexpr std::pair<SceneNodeType, const char*> notOffered[] = {
            { SceneNodeType::TYPE_SUBMESH, "a mesh adds its own" },
            { SceneNodeType::TYPE_VEGETATION, "a terrain adds its own" }
        };

        for ( U16 i = 0u; i < to_base( SceneNodeType::COUNT ); ++i )
        {
            const SceneNodeType type = static_cast<SceneNodeType>( i );
            CAPTURE( Names::sceneNodeType[i] );
            const bool offered = AnyKind( [type]( const NodeKindInfo& info ) { return info._type == type; } );
            const bool excused = std::ranges::any_of( notOffered, [type]( const auto& entry ) { return entry.first == type; } );
            CHECK( offered != excused );
        }
    }

    TEST_CASE( "The Add menu offers every component that makes a kind of node", "[editor][node_catalogue]" )
    {
        constexpr ComponentType partsOfOtherNodes[] = {
            ComponentType::TRANSFORM,
            ComponentType::ANIMATION,
            ComponentType::INVERSE_KINEMATICS,
            ComponentType::RAGDOLL,
            ComponentType::NAVIGATION,
            ComponentType::BOUNDS,
            ComponentType::RENDERING,
            ComponentType::NETWORKING,
            ComponentType::UNIT,
            ComponentType::RIGID_BODY,
            ComponentType::SELECTION,
            ComponentType::SCRIPT
        };

        for ( U32 bit = 1u; bit <= to_base( ComponentType::COUNT ); ++bit )
        {
            const ComponentType component = static_cast<ComponentType>( toBit( bit ) );
            CAPTURE( TypeUtil::ComponentTypeToString( component ) );
            const bool offered = AnyKind( [component]( const NodeKindInfo& info ) { return info._component == component; } );
            const bool excused = std::ranges::find( partsOfOtherNodes, component ) != std::end( partsOfOtherNodes );
            CHECK( offered != excused );
        }
    }

    TEST_CASE( "Every kind of node has a template that creates it", "[editor][node_catalogue]" )
    {
        platformInitRunListener::PlatformInit();

        for ( U8 i = 0u; i < to_base( NodeKind::COUNT ); ++i )
        {
            const NodeKind kind = static_cast<NodeKind>( i );
            const NodeKindInfo& info = GetNodeKindInfo( kind );
            CAPTURE( info._label, info._templateName );
            CHECK( ( std::string_view{ info._nodeName }.empty() == ( kind == NodeKind::MODEL ) ) );

            XML::Document document;
            REQUIRE( XML::readXML( TemplatePath( info ), document ) );
            const XML::Node root = document.root();

            CHECK( root.child( "static" ).tryValue<bool>().has_value() );
            CHECK( root.child( TypeUtil::ComponentTypeToString( ComponentType::TRANSFORM ) ).valid() );
            if ( info._component != ComponentType::COUNT )
            {
                CHECK( root.child( TypeUtil::ComponentTypeToString( info._component ) ).valid() );
            }
            if ( IsPrimitive( info._type ) )
            {
                CHECK( root.child( "model" ).text() == Names::sceneNodeType[to_base( info._type )] );
            }
            if ( info._type == SceneNodeType::TYPE_PARTICLE_EMITTER )
            {
                ParticleEmitterSettings settings;
                CHECK( root.child( "particles" ).valid() );
                CHECK( LoadParticleEmitterSettings( root, settings ) );
            }
        }
    }

    TEST_CASE( "A new shape can be added to an empty scene, and nothing while it plays", "[editor][node_catalogue]" )
    {
        for ( U8 i = 0u; i < to_base( NodeKind::COUNT ); ++i )
        {
            const NodeKind kind = static_cast<NodeKind>( i );
            CAPTURE( GetNodeKindInfo( kind )._label );
            CHECK( NodeKindBlockedReason( kind, {} ) == nullptr );
            CHECK( NodeKindBlockedReason( kind, { ._simulationPlaying = true } ) != nullptr );
            CHECK( NodeKindBlockedReason( kind, { ._parentIsRoot = false, ._parentIsSaved = false } ) != nullptr );
            CHECK( NodeKindBlockedReason( kind, { ._parentType = SceneNodeType::TYPE_SKY, ._parentIsRoot = false } ) != nullptr );
            CHECK( NodeKindBlockedReason( kind, { ._parentType = SceneNodeType::TYPE_INFINITEPLANE, ._parentIsRoot = false } ) != nullptr );
        }
    }

    TEST_CASE( "Nodes that belong to the whole scene are limited", "[editor][node_catalogue]" )
    {
        const NodeAddContext child{ ._parentIsRoot = false };
        CHECK( NodeKindBlockedReason( NodeKind::SKY, child ) != nullptr );
        CHECK( NodeKindBlockedReason( NodeKind::INFINITE_PLANE, child ) != nullptr );
        CHECK( NodeKindBlockedReason( NodeKind::TERRAIN, child ) != nullptr );
        CHECK( NodeKindBlockedReason( NodeKind::BOX, child ) == nullptr );
        CHECK( NodeKindBlockedReason( NodeKind::WATER, child ) == nullptr );

        CHECK( NodeKindBlockedReason( NodeKind::SKY, { ._skies = 1u } ) != nullptr );
        CHECK( NodeKindBlockedReason( NodeKind::SKY, { ._infinitePlanes = 1u } ) == nullptr );
        CHECK( NodeKindBlockedReason( NodeKind::INFINITE_PLANE, { ._infinitePlanes = 1u } ) != nullptr );
        CHECK( NodeKindBlockedReason( NodeKind::INFINITE_PLANE, { ._skies = 1u } ) == nullptr );
        CHECK( NodeKindBlockedReason( NodeKind::TERRAIN, { ._terrains = 1u } ) != nullptr );
        CHECK( NodeKindBlockedReason( NodeKind::TERRAIN, { ._skies = 1u, ._infinitePlanes = 1u } ) == nullptr );

        CHECK( NodeKindBlockedReason( NodeKind::WATER, { ._waterBodies = GLOBAL_WATER_BODIES_COUNT - 1u } ) == nullptr );
        CHECK( NodeKindBlockedReason( NodeKind::WATER, { ._waterBodies = GLOBAL_WATER_BODIES_COUNT } ) != nullptr );
    }

    TEST_CASE( "New nodes get the first free name", "[editor][node_catalogue]" )
    {
        vector<string> taken;
        const auto isTaken = [&taken]( const std::string_view name ) { return std::ranges::find( taken, name ) != taken.end(); };

        CHECK( UniqueNodeName( "Box", isTaken ) == "Box" );
        taken = { "Box", "Box 3" };
        CHECK( UniqueNodeName( "Box", isTaken ) == "Box 2" );
        taken = { "Box", "Box 2", "Box 3" };
        CHECK( UniqueNodeName( "Box", isTaken ) == "Box 4" );

        const string longName( 100u, 'a' );
        const Str<64> first = UniqueNodeName( longName, []( std::string_view ) { return false; } );
        taken = { first.c_str() };
        const Str<64> second = UniqueNodeName( longName, isTaken );
        CHECK( second != first );
        CHECK( second.size() < Str<64>::kMaxSize );
        taken.clear();
        CHECK( UniqueNodeName( second.c_str(), isTaken ) == second );

        const string character = "\xC3\xA9"; // e with an acute accent
        for ( size_t start = 40u; start < 60u; ++start )
        {
            CAPTURE( start );
            const string base = string( start, 'a' ) + character + string( 40u, 'b' );
            const string name = UniqueNodeName( base, []( std::string_view ) { return false; } ).c_str();
            CHECK( name.ends_with( character[0] ) == false );
        }
    }

    TEST_CASE( "The name of a copy counts on from the number in the original", "[editor][node_catalogue]" )
    {
        vector<string> taken = { "Box", "Room 101", "Lamp 7", "Lamp 8", "Date 20261231", "12" };
        const auto isTaken = [&taken]( const std::string_view name ) { return std::ranges::find( taken, name ) != taken.end(); };

        CHECK( UniqueCopyName( "Box", isTaken ) == "Box 2" );
        CHECK( UniqueCopyName( "Room 101", isTaken ) == "Room 102" );
        CHECK( UniqueCopyName( "Lamp 7", isTaken ) == "Lamp 9" );
        CHECK( UniqueCopyName( "Date 20261231", isTaken ) == "Date 20261231 2" );
        CHECK( UniqueCopyName( "12", isTaken ) == "12 2" );
        CHECK( UniqueCopyName( "Wheel 0", isTaken ) == "Wheel 2" );
    }
} //namespace Divide
