// Copyright (c) 2026 DIVIDE-Studio

#include "UnitTests/unitTestCommon.h"
#include "Scenes/Headers/SceneState.h"
#include "XMLTestHelpers.h"

namespace Divide
{
    namespace
    {
        [[nodiscard]] SceneFogSettings MakeFog( const F32 density, const F32 scatter, const bool scattersLight )
        {
            SceneFogSettings fog{};
            fog._details._colourAndDensity = { 0.25f, 0.5f, 0.75f, density };
            fog._details._colourSunScatter.a = scatter;
            fog._scattersLight = scattersLight;
            return fog;
        }
    }

    TEST_CASE( "Scene fog keeps the defaults for fields its XML lacks", "[scene][fog]" )
    {
        platformInitRunListener::PlatformInit();
        const SceneFogSettings defaults = MakeFog( 0.07f, 0.007f, false );

        XML::Document tree;
        UnitTests::PutXML( tree.root(), "options.visibility", 100.f );
        CHECK( LoadSceneFogSettings( tree.root(), defaults ) == defaults );

        UnitTests::PutXML( tree.root(), "fog.scattersLight", true );
        UnitTests::PutXML( tree.root(), "fog.fogColour@g", 0.125f );
        const SceneFogSettings partial = LoadSceneFogSettings( tree.root(), defaults );
        CHECK( partial._scattersLight );
        CHECK( partial._details._colourAndDensity.g == 0.125f );
        CHECK( partial._details._colourAndDensity.r == defaults._details._colourAndDensity.r );
        CHECK( partial._details._colourAndDensity.a == defaults._details._colourAndDensity.a );
        CHECK( partial._details._colourSunScatter.a == defaults._details._colourSunScatter.a );
    }

    TEST_CASE( "Scene fog survives a save and load", "[scene][fog]" )
    {
        platformInitRunListener::PlatformInit();
        const bool scattersLight = GENERATE( false, true );
        const SceneFogSettings fog = MakeFog( 0.0625f, 0.125f, scattersLight );

        XML::Document tree;
        SaveSceneFogSettings( tree.root(), fog );
        // Defaults that differ in every field, so nothing passes by falling back to them
        CHECK( LoadSceneFogSettings( tree.root(), MakeFog( 0.5f, 0.5f, !scattersLight ) ) == fog );
    }
}
