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
}
