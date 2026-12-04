// Copyright (c) 2026 DIVIDE-Studio
#include "UnitTests/unitTestCommon.h"

namespace Divide
{
    TEST_CASE( "XML golden fixtures cover every required shape", "[xml][golden]" )
    {
        const std::filesystem::path fixtureDirectory = std::filesystem::path{ __FILE__ }.parent_path() / "XMLGoldenFixtures";

        const vector<std::string_view> requiredShapes
        {
            "scene-root",
            "node-graph",
            "terrain-descriptor",
            "material",
            "key-bindings",
            "config",
            "comment",
            "entities",
            "malformed-truncated",
            "malformed-mismatched-tag",
            "malformed-unterminated-comment",
            "malformed-unquoted-attribute",
        };

        for ( const std::string_view shape : requiredShapes )
        {
            const std::filesystem::path fixture = fixtureDirectory / ( std::string{ shape } + ".xml" );
            INFO( "missing golden fixture for XML shape '" << shape << "'" );
            CHECK( std::filesystem::is_regular_file( fixture ) );
        }
    }
}
