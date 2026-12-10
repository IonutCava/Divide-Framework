// Copyright (c) 2026 DIVIDE-Studio
#include "UnitTests/unitTestCommon.h"
#include "Platform/File/Headers/FileManagement.h"

#include "Utility/Headers/XMLParser.h"

namespace Divide
{
    namespace
    {
        const std::filesystem::path FixtureDirectory = std::filesystem::path{ __FILE__ }.parent_path() / "XMLGoldenFixtures";
    }

    TEST_CASE( "XML golden fixtures parse with the current XML layer", "[xml][golden]" )
    {
        platformInitRunListener::PlatformInit();
        const platformInitRunListener::LocalizationScope localization{};

        const vector<std::string_view> validShapes
        {
            "scene-root",
            "node-graph",
            "terrain-descriptor",
            "material",
            "key-bindings",
            "config",
            "comment",
            "entities",
        };

        const vector<std::string_view> malformedShapes
        {
            "malformed-truncated",
            "malformed-mismatched-tag",
            "malformed-unterminated-comment",
            "malformed-unquoted-attribute",
        };

        for ( const std::string_view shape : validShapes )
        {
            const std::filesystem::path fixture = FixtureDirectory / ( std::string{ shape } + ".xml" );
            INFO( "valid golden fixture for XML shape '" << shape << "'" );
            REQUIRE( fileExists( ResourcePath{ fixture } ) );

            XML::Document document;
            CHECK( XML::readXML( ResourcePath{ fixture.string() }, document ) );
            CHECK( document.root().firstChild().valid() );
        }

        for ( const std::string_view shape : malformedShapes )
        {
            const std::filesystem::path fixture = FixtureDirectory / ( std::string{ shape } + ".xml" );
            INFO( "malformed golden fixture for XML shape '" << shape << "'" );
            REQUIRE( fileExists( ResourcePath{ fixture } ) );

            XML::Document document;
            CHECK_FALSE( XML::readXML( ResourcePath{ fixture.string() }, document ) );
        }
    }

    TEST_CASE( "XML golden entities decode in attributes and text", "[xml][golden]" )
    {
        platformInitRunListener::PlatformInit();
        const platformInitRunListener::LocalizationScope localization{};

        const std::filesystem::path fixture = FixtureDirectory / "entities.xml";
        REQUIRE( fileExists( ResourcePath{ fixture } ) );

        XML::Document document;
        REQUIRE( XML::readXML( ResourcePath{ fixture.string() }, document ) );

        const XML::Node node = document.root().child( "entities" ).child( "node" );
        CHECK( node.attribute( "name" ) == "Rock & Moss" );
        CHECK( node.child( "note" ).text() == "a < b > c \"quoted\" 'single' A" );
    }
}
