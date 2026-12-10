// Copyright (c) 2026 DIVIDE-Studio

#include "UnitTests/unitTestCommon.h"

#include "Core/Headers/EngineCommandLine.h"
#include "Core/Headers/RenderSmokeTest.h"

#include <array>

namespace Divide
{
    TEST_CASE( "Engine command-line options collect and share startup flags", "[command_line]" )
    {
        std::vector<std::string_view> arguments;
        CHECK_FALSE( CollectCommandLineArguments( -1, nullptr, arguments ) );
        CHECK_FALSE( CollectCommandLineArguments( 1, nullptr, arguments ) );
        REQUIRE( CollectCommandLineArguments( 0, nullptr, arguments ) );
        CHECK( arguments.empty() );

        char executable[] = "Divide-Framework";
        char copyright[] = "--DISABLECOPYRIGHT";
        char renderDebug[] = "--disableRenderAPIDebugging";
        char renderAssert[] = "--disableAssertOnRenderAPIError";
        char spirv[] = "--disableSPIRVForOpenGL";
        char spirvOn[] = "--enableSPIRVForOpenGL";
        char editor[] = "--disableEditor";
        char project[] = "--project=Games";
        char scene[] = "--scene=Main";
        char* argv[] = { executable, copyright, renderDebug, renderAssert, spirv, spirvOn, editor, project, scene };

        REQUIRE( CollectCommandLineArguments( to_I32( std::size( argv ) ), argv, arguments ) );
        REQUIRE( arguments.size() == std::size( argv ) - 1u );
        const EngineCommandLine options = ParseEngineCommandLine( to_I32( std::size( argv ) ), argv, arguments );

        CHECK( options._argc == to_I32( std::size( argv ) ) );
        CHECK( options._argv == argv );
        CHECK( options._flags._disableCopyright );
        CHECK( options._flags._disableRenderAPIDebugging );
        CHECK( options._flags._disableAssertOnRenderAPIError );
        CHECK( options._flags._disableSPIRVForOpenGL );
        CHECK( options._flags._enableSPIRVForOpenGL );
        CHECK( options._flags._disableEditor );
        CHECK( options._startup._project == "Games" );
        CHECK( options._startup._scene == "Main" );
        CHECK( options._startup._editor == StartupLaunch::EditorOverride::DISABLE );
        CHECK( options._startupValid );
        CHECK( options._startupParseError.empty() );
    }

    TEST_CASE( "OpenGL SPIR-V input flags are told apart and disable wins over enable", "[command_line][opengl_spirv]" )
    {
        char executable[] = "Divide-Framework";
        char spirvOn[] = "--enableSPIRVForOpenGL";
        char spirvOff[] = "--disableSPIRVForOpenGL";

        const auto parse = []( std::span<char*> argv )
        {
            std::vector<std::string_view> arguments;
            REQUIRE( CollectCommandLineArguments( to_I32( argv.size() ), argv.data(), arguments ) );
            return ParseEngineCommandLine( to_I32( argv.size() ), argv.data(), arguments )._flags;
        };

        char* noneArgv[] = { executable };
        char* enableArgv[] = { executable, spirvOn };
        char* disableArgv[] = { executable, spirvOff };
        char* bothArgv[] = { executable, spirvOn, spirvOff };
        const EngineCommandLineFlags none = parse( noneArgv );
        const EngineCommandLineFlags enable = parse( enableArgv );
        const EngineCommandLineFlags disable = parse( disableArgv );
        const EngineCommandLineFlags both = parse( bothArgv );

        CHECK( enable._enableSPIRVForOpenGL );
        CHECK_FALSE( enable._disableSPIRVForOpenGL );
        CHECK( disable._disableSPIRVForOpenGL );
        CHECK_FALSE( disable._enableSPIRVForOpenGL );

        for ( const bool configured : { false, true } )
        {
            CAPTURE( configured );
            CHECK( ResolveSPIRVForOpenGL( none, configured ) == configured );
            CHECK( ResolveSPIRVForOpenGL( enable, configured ) );
            CHECK_FALSE( ResolveSPIRVForOpenGL( disable, configured ) );
            CHECK_FALSE( ResolveSPIRVForOpenGL( both, configured ) );
        }
    }

    TEST_CASE( "Engine command-line flags preserve exact valueless and malformed startup behavior", "[command_line]" )
    {
        char executable[] = "Divide-Framework";
        char debugWithValue[] = "--disableRenderAPIDebugging=false";
        char editorWithValue[] = "--disableEditor=false";
        char* valuedArgv[] = { executable, debugWithValue, editorWithValue };
        std::vector<std::string_view> arguments;
        REQUIRE( CollectCommandLineArguments( to_I32( std::size( valuedArgv ) ), valuedArgv, arguments ) );

        const EngineCommandLine valued = ParseEngineCommandLine( to_I32( std::size( valuedArgv ) ), valuedArgv, arguments );
        CHECK_FALSE( valued._flags._disableRenderAPIDebugging );
        CHECK_FALSE( valued._flags._disableEditor );
        CHECK( valued._startupValid );
        CHECK( valued._startup._editor == StartupLaunch::EditorOverride::UNSPECIFIED );
        CHECK( valued._startupParseError.empty() );

        char disableEditorA[] = "--disableEditor";
        char disableEditorB[] = "--disableEditor";
        char* duplicateArgv[] = { executable, disableEditorA, disableEditorB };
        REQUIRE( CollectCommandLineArguments( to_I32( std::size( duplicateArgv ) ), duplicateArgv, arguments ) );

        const EngineCommandLine duplicate = ParseEngineCommandLine( to_I32( std::size( duplicateArgv ) ), duplicateArgv, arguments );
        CHECK( duplicate._flags._disableEditor );
        CHECK_FALSE( duplicate._startupValid );
        CHECK( duplicate._startup._editor == StartupLaunch::EditorOverride::UNSPECIFIED );
        CHECK( duplicate._startupParseError == "Duplicate editor mode argument" );

        char smokeMode[] = "--vulkanSmokeTest";
        char output[] = "--smokeOutput=C:\\smoke";
        char run[] = "--smokeRun=attempt";
        char* smokeArgv[] = { executable, smokeMode, output, run, disableEditorA, disableEditorB };
        REQUIRE( CollectCommandLineArguments( to_I32( std::size( smokeArgv ) ), smokeArgv, arguments ) );

        const EngineCommandLine duplicateSmoke = ParseEngineCommandLine( to_I32( std::size( smokeArgv ) ), smokeArgv, arguments );
        RenderSmokeTest::Options smokeOptions;
        std::string error;
        CHECK( RenderSmokeTest::ParseOptions( arguments, smokeOptions, error,
                                              { ._disableEditor = duplicateSmoke._flags._disableEditor } ) ==
               RenderSmokeTest::ParseResult::ERROR );

        char enableEditor[] = "--enableEditor";
        char* conflictingSmokeArgv[] = { executable, smokeMode, output, run, enableEditor, disableEditorA };
        REQUIRE( CollectCommandLineArguments( to_I32( std::size( conflictingSmokeArgv ) ), conflictingSmokeArgv, arguments ) );

        const EngineCommandLine conflictingSmoke =
            ParseEngineCommandLine( to_I32( std::size( conflictingSmokeArgv ) ), conflictingSmokeArgv, arguments );
        CHECK( conflictingSmoke._startupParseError == "--enableEditor and --disableEditor cannot be combined" );
        CHECK( RenderSmokeTest::ParseOptions( arguments, smokeOptions, error,
                                              { ._disableEditor = conflictingSmoke._flags._disableEditor } ) ==
               RenderSmokeTest::ParseResult::ERROR );
    }

    TEST_CASE( "Render smoke compatibility consumes shared engine flags", "[command_line][render_smoke]" )
    {
        const auto rejectsSmoke = []( const std::string_view incompatibleFlag, const bool disablesEditor )
        {
            char executable[] = "Divide-Framework";
            char smokeMode[] = "--vulkanSmokeTest";
            char output[] = "--smokeOutput=C:\\smoke";
            char run[] = "--smokeRun=attempt";
            std::string flag{ incompatibleFlag };
            char* argv[] = { executable, smokeMode, output, run, flag.data() };

            std::vector<std::string_view> arguments;
            REQUIRE( CollectCommandLineArguments( to_I32( std::size( argv ) ), argv, arguments ) );
            const EngineCommandLine commandLine = ParseEngineCommandLine( to_I32( std::size( argv ) ), argv, arguments );

            RenderSmokeTest::StartupCompatibility compatibility
            {
                ._disableRenderAPIDebugging = commandLine._flags._disableRenderAPIDebugging,
                ._disableEditor = commandLine._flags._disableEditor
            };
            const bool flagConsumed = disablesEditor ? compatibility._disableEditor : compatibility._disableRenderAPIDebugging;
            CHECK( flagConsumed );

            RenderSmokeTest::Options smokeOptions;
            std::string error;
            CHECK( RenderSmokeTest::ParseOptions( arguments, smokeOptions, error, compatibility ) == RenderSmokeTest::ParseResult::ERROR );
        };

        rejectsSmoke( "--disableRenderAPIDebugging", false );
        rejectsSmoke( "--disableEditor", true );
        rejectsSmoke( "--DISABLEEDITOR", true );
    }
}
