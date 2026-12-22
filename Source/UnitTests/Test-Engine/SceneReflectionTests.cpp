// Copyright (c) 2026 DIVIDE-Studio

#include "UnitTests/unitTestCommon.h"
#include "Scenes/Headers/SceneState.h"
#include "Utility/Headers/XMLNode.h"

namespace Divide
{
    TEST_CASE( "Scene reflection settings inherit the global value when the scene leaves it out or gets it wrong", "[scene][reflection][xml]" )
    {
        platformInitRunListener::PlatformInit();

        XML::Document legacy;
        REQUIRE( legacy.parse( "<assets>assets.xml</assets>", XML::Whitespace::KEEP, "legacy scene" ) );
        CHECK( LoadSceneReflectionSettings( legacy.root() ) == SceneReflectionSettings{} );

        XML::Document partial;
        REQUIRE( partial.parse( "<reflection><includeDynamicObjects>true</includeDynamicObjects></reflection>",
                                XML::Whitespace::KEEP, "partial scene" ) );
        const SceneReflectionSettings loaded = LoadSceneReflectionSettings( partial.root() );
        CHECK( loaded._includeDynamicObjects == true );

        XML::Document invalid;
        REQUIRE( invalid.parse( "<reflection><includeDynamicObjects>maybe</includeDynamicObjects></reflection>",
                                XML::Whitespace::KEEP, "invalid scene" ) );
        CHECK( LoadSceneReflectionSettings( invalid.root() ) == SceneReflectionSettings{} );
    }

    TEST_CASE( "A scene decides on moving objects for planar reflections only", "[scene][reflection]" )
    {
        const bool globalValue = GENERATE( false, true );
        CHECK( SceneReflectionSettings{}.includeDynamicObjects( globalValue, ReflectorType::PLANAR ) == globalValue );

        const SceneReflectionSettings settings{ ._includeDynamicObjects = !globalValue };
        CHECK( settings.includeDynamicObjects( globalValue, ReflectorType::PLANAR ) == !globalValue );
        CHECK( settings.includeDynamicObjects( globalValue, ReflectorType::CUBE ) == globalValue );
    }

    TEST_CASE( "Scene reflection settings survive a save and load, and an empty set leaves no element", "[scene][reflection][xml]" )
    {
        platformInitRunListener::PlatformInit();

        const SceneReflectionSettings settings{ ._includeDynamicObjects = false };
        XML::Document tree;
        SaveSceneReflectionSettings( tree.root(), settings );
        CHECK( LoadSceneReflectionSettings( tree.root() ) == settings );

        SaveSceneReflectionSettings( tree.root(), SceneReflectionSettings{} );
        CHECK_FALSE( tree.root().child( "reflection" ).valid() );
    }
}
