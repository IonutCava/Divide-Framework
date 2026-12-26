// Copyright (c) 2026 DIVIDE-Studio

#include "UnitTests/unitTestCommon.h"
#include "Scenes/Headers/SceneState.h"
#include "UnitTests/Test-Engine/XMLTestHelpers.h"

namespace Divide
{
    namespace
    {
        [[nodiscard]] FogDetails MakeFog( const F32 density, const F32 scatter )
        {
            FogDetails fog{};
            fog._colourAndDensity   = { 0.25f, 0.5f, 0.75f, density };
            fog._colourSunScatter.a = scatter;
            return fog;
        }
    }

    TEST_CASE( "Scene fog keeps the defaults for fields its XML lacks", "[scene][fog]" )
    {
        platformInitRunListener::PlatformInit();
        const FogDetails defaults = MakeFog( 0.07f, 0.007f );

        XML::Document tree;
        UnitTests::PutXML( tree.root(), "options.visibility", 100.f );
        CHECK( LoadSceneFog( tree.root(), defaults ) == defaults );

        UnitTests::PutXML( tree.root(), "fog.fogColour@g", 0.125f );
        const FogDetails partial = LoadSceneFog( tree.root(), defaults );
        CHECK( partial._colourAndDensity.g == 0.125f );
        CHECK( partial._colourAndDensity.r == defaults._colourAndDensity.r );
        CHECK( partial._colourAndDensity.a == defaults._colourAndDensity.a );
        CHECK( partial._colourSunScatter.a == defaults._colourSunScatter.a );
    }

    TEST_CASE( "Scene fog survives a save and load", "[scene][fog]" )
    {
        platformInitRunListener::PlatformInit();
        const FogDetails fog = MakeFog( 0.0625f, 0.125f );

        XML::Document tree;
        SaveSceneFog( tree.root(), fog );
        // Defaults that differ in every field, so nothing passes by falling back to them
        FogDetails defaults = MakeFog( 0.5f, 0.5f );
        defaults._colourAndDensity.rgb = { 1.f, 1.f, 1.f };
        CHECK( LoadSceneFog( tree.root(), defaults ) == fog );
    }

    TEST_CASE( "Only a scene with a night fog colour changes its fog at night", "[scene][fog]" )
    {
        platformInitRunListener::PlatformInit();
        const FColour3 day{ 0.5f, 0.6f, 0.7f };

        XML::Document tree;
        SaveSceneFog( tree.root(), MakeFog( 0.1f, 0.2f ) );
        SaveSceneNightFogColour( tree.root(), std::nullopt );
        CHECK_FALSE( LoadSceneNightFogColour( tree.root() ).has_value() );
        CHECK( FogColourInDarkness( day, std::nullopt, 1.f ) == day );

        SaveSceneNightFogColour( tree.root(), FColour3{ 0.f, 0.125f, 0.25f } );
        const std::optional<FColour3> night = LoadSceneNightFogColour( tree.root() );
        REQUIRE( night.has_value() );
        CHECK( *night == FColour3{ 0.f, 0.125f, 0.25f } );
        CHECK( FogColourInDarkness( day, night, 0.f ) == day );
        CHECK( FogColourInDarkness( day, night, 1.f ) == *night );
        CHECK( LoadSceneFog( tree.root(), FogDetails{} ) == MakeFog( 0.1f, 0.2f ) );
    }

    TEST_CASE( "A scene can turn the sun's glow in its fog off", "[scene][fog]" )
    {
        platformInitRunListener::PlatformInit();

        XML::Document tree;
        CHECK( LoadSceneFogSunGlow( tree.root() ) == DEFAULT_FOG_SUN_GLOW );
        SaveSceneFogSunGlow( tree.root(), 0.f );
        CHECK( LoadSceneFogSunGlow( tree.root() ) == 0.f );
        SaveSceneFogSunGlow( tree.root(), -1.f );
        CHECK( LoadSceneFogSunGlow( tree.root() ) == 0.f );
    }
}
