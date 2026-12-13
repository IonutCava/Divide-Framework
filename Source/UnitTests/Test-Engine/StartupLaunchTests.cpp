// Copyright (c) 2026 DIVIDE-Studio
#include "UnitTests/unitTestCommon.h"
#include "Platform/File/Headers/FileManagement.h"
#include "Core/Headers/Configuration.h"
#include "Core/Headers/StartupLaunch.h"
#include "ProjectManager/SceneLaunch.h"

#include <array>
#include <fstream>

namespace Divide
{
    namespace
    {
        using namespace StartupLaunch;

        struct ParseOutcome
        {
            bool _ok{ false };
            Options _options;
            std::string _error;
        };

        ParseOutcome Parse( const std::vector<std::string_view>& arguments )
        {
            ParseOutcome outcome;
            outcome._ok = ParseOptions( arguments, outcome._options, outcome._error );
            return outcome;
        }

        std::string Utf8( const std::u8string_view text )
        {
            return std::string{ reinterpret_cast<const char*>( text.data() ), text.size() };
        }

        struct TempProject
        {
            TempProject()
            {
                do
                {
                    _root = getTemporaryDirectory().fileSystemPath() / ( "dvd_startup_launch_" + std::to_string( std::chrono::steady_clock::now().time_since_epoch().count() ) );
                } while ( entryExists( ResourcePath{ _root } ) );
                REQUIRE( createDirectory( ResourcePath{ _root } ) == FileError::NONE );
            }

            ~TempProject()
            {
                const FileError removeError = removeDirectory( ResourcePath{ _root } );
                DIVIDE_UNUSED( removeError );
            }

            void addScene( const std::filesystem::path& name, const bool withXml )
            {
                REQUIRE( createDirectory( ResourcePath{ _root / "Scenes" / name } ) == FileError::NONE );
                if ( withXml )
                {
                    std::filesystem::path xml = name;
                    xml += ".xml";
                    std::ofstream{ _root / "Scenes" / xml } << "<scene/>";
                }
            }

            std::filesystem::path _root;
        };

        const SceneCandidate* Find( const SceneDiscovery& discovery, const std::string_view name )
        {
            for ( const SceneCandidate& scene : discovery._scenes )
            {
                if ( scene._name == name )
                {
                    return &scene;
                }
            }
            return nullptr;
        }
    }

    TEST_CASE( "Startup arguments carry project, scene and editor override as single argv elements", "[startup_launch]" )
    {
        SECTION( "no arguments leave everything unspecified" )
        {
            const ParseOutcome outcome = Parse( { "--someOtherFlag", "positional" } );
            REQUIRE( outcome._ok );
            CHECK_FALSE( outcome._options._project.has_value() );
            CHECK_FALSE( outcome._options._scene.has_value() );
            CHECK( outcome._options._editor == EditorOverride::UNSPECIFIED );
        }
        SECTION( "names keep spaces and punctuation" )
        {
            const ParseOutcome outcome = Parse( { "--project=Rendering Experiments", "--scene=Test PBR (v2) & more=1", "--enableEditor" } );
            REQUIRE( outcome._ok );
            CHECK( outcome._options._project == "Rendering Experiments" );
            CHECK( outcome._options._scene == "Test PBR (v2) & more=1" );
            CHECK( outcome._options._editor == EditorOverride::ENABLE );
        }
        SECTION( "flag names are matched case-insensitively and values are not altered" )
        {
            const ParseOutcome outcome = Parse( { "--PROJECT=MixedCase", "--disableeditor" } );
            REQUIRE( outcome._ok );
            CHECK( outcome._options._project == "MixedCase" );
            CHECK( outcome._options._editor == EditorOverride::DISABLE );
        }
        SECTION( "a project alone is valid" )
        {
            const ParseOutcome outcome = Parse( { "--project=Games" } );
            REQUIRE( outcome._ok );
            CHECK_FALSE( outcome._options._scene.has_value() );
        }
    }

    TEST_CASE( "Invalid startup arguments are rejected with a clear message", "[startup_launch]" )
    {
        const auto expectFailure = []( const std::vector<std::string_view>& arguments, const std::string_view expectedFragment )
        {
            const ParseOutcome outcome = Parse( arguments );
            CHECK_FALSE( outcome._ok );
            CHECK( outcome._error.find( expectedFragment ) != std::string::npos );
        };

        expectFailure( { "--project=A", "--project=B" }, "Duplicate --project" );
        expectFailure( { "--project=A", "--scene=X", "--scene=Y" }, "Duplicate --scene" );
        expectFailure( { "--enableEditor", "--disableEditor" }, "cannot be combined" );
        expectFailure( { "--enableEditor", "--enableEditor" }, "Duplicate editor" );
        expectFailure( { "--project=" }, "non-empty" );
        expectFailure( { "--project", "Games" }, "=<name>" );
        expectFailure( { "--project=A", "--scene" }, "=<name>" );
        expectFailure( { "--project=A", "--scene=" }, "non-empty" );
        expectFailure( { "--scene=Only" }, "--scene requires --project" );
        expectFailure( { "--scene", "--project=" }, "--scene requires =<name>" );
        expectFailure( { "--project=A", "--project=" }, "Duplicate --project" );

        const std::string tooLong = "--project=" + std::string( MAX_NAME_BYTES + 1u, 'x' );
        expectFailure( { tooLong }, "longer than" );
    }

    TEST_CASE( "Unrelated arguments do not become startup options", "[startup_launch]" )
    {
        const ParseOutcome outcome = Parse( { "--project-extra=Games", "--enableEditor=true", "--project=Games" } );
        REQUIRE( outcome._ok );
        CHECK( outcome._options._project == "Games" );
        CHECK( outcome._options._editor == EditorOverride::UNSPECIFIED );
    }

    TEST_CASE( "Failed parsing leaves the output options untouched", "[startup_launch]" )
    {
        Options options;
        options._project = "Existing";
        std::string error;
        const std::array<std::string_view, 2> arguments{ "--project=New", "--project=Again" };
        CHECK_FALSE( ParseOptions( arguments, options, error ) );
        CHECK( options._project == "Existing" );
    }

    TEST_CASE( "Launch requests round trip through argv for punctuation and Unicode names", "[startup_launch]" )
    {
        const std::vector<std::pair<std::string, std::string>> names
        {
            { "Games", "WarScene" },
            { "Rendering Experiments", "TestPBR" },
            { "Proj (copy) #2 & co", "Scene, v1.2 [final] = ok" },
            { Utf8( u8"Projet \u00E9t\u00E9" ), Utf8( u8"Sc\u00E8ne \u2603 \u65E5\u672C\u8A9E" ) },
            { std::string( MAX_NAME_BYTES, 'p' ), std::string( MAX_NAME_BYTES, 's' ) },
        };

        for ( const auto& [project, scene] : names )
        {
            for ( const bool editorMode : { false, true } )
            {
                const LaunchRequest request{ project, scene, editorMode };
                const std::vector<std::string> built = BuildArguments( request );
                REQUIRE( built.size() == 3u );

                std::vector<std::string_view> arguments( built.begin(), built.end() );
                const ParseOutcome outcome = Parse( arguments );
                REQUIRE( outcome._ok );
                CHECK( outcome._options._project == project );
                CHECK( outcome._options._scene == scene );
                CHECK( outcome._options._editor == ( editorMode ? EditorOverride::ENABLE : EditorOverride::DISABLE ) );
            }
        }
    }

    TEST_CASE( "Editor startup keeps the legacy default and honours explicit overrides", "[startup_launch]" )
    {
        // Legacy: with no flag the editor opens if and only if this is an editor build.
        CHECK( ResolveEditorStartup( EditorOverride::UNSPECIFIED, true, true ) == EditorStartup::OPEN );
        CHECK( ResolveEditorStartup( EditorOverride::UNSPECIFIED, false, true ) == EditorStartup::CLOSED );
        CHECK( ResolveEditorStartup( EditorOverride::UNSPECIFIED, false, false ) == EditorStartup::CLOSED );

        CHECK( ResolveEditorStartup( EditorOverride::ENABLE, true, true ) == EditorStartup::OPEN );
        CHECK( ResolveEditorStartup( EditorOverride::ENABLE, false, true ) == EditorStartup::OPEN );
        CHECK( ResolveEditorStartup( EditorOverride::ENABLE, false, false ) == EditorStartup::UNAVAILABLE );

        CHECK( ResolveEditorStartup( EditorOverride::DISABLE, true, true ) == EditorStartup::CLOSED );
        CHECK( ResolveEditorStartup( EditorOverride::DISABLE, false, false ) == EditorStartup::CLOSED );
    }

    TEST_CASE( "Smoke selection keeps its precedence and rejects conflicting scenes", "[startup_launch][render_smoke]" )
    {
        std::string warning;
        std::string error;

        SECTION( "--project still works with smoke when no smoke project is given" )
        {
            Options options;
            options._project = "Games";
            options._scene = "WarScene";
            CHECK( ApplySmokeSelection( options, {}, {}, warning, error ) );
            CHECK( options._project == "Games" );
            CHECK( options._scene == "WarScene" );
            CHECK( warning.empty() );
        }
        SECTION( "smoke project takes precedence over a different --project" )
        {
            Options options;
            options._project = "Games";
            CHECK( ApplySmokeSelection( options, "Rendering Experiments", {}, warning, error ) );
            CHECK( options._project == "Rendering Experiments" );
            CHECK_FALSE( warning.empty() );
        }
        SECTION( "smoke scene becomes the scene override" )
        {
            Options options;
            CHECK( ApplySmokeSelection( options, "Rendering Experiments", "TestPBR", warning, error ) );
            CHECK( options._project == "Rendering Experiments" );
            CHECK( options._scene == "TestPBR" );
        }
        SECTION( "matching --scene and --smokeScene is accepted" )
        {
            Options options;
            options._project = "Rendering Experiments";
            options._scene = "TestPBR";
            CHECK( ApplySmokeSelection( options, "Rendering Experiments", "TestPBR", warning, error ) );
            CHECK( warning.empty() );
        }
        SECTION( "--scene that differs from --smokeScene is an error" )
        {
            Options options;
            options._project = "Rendering Experiments";
            options._scene = "TestReflections";
            CHECK_FALSE( ApplySmokeSelection( options, "Rendering Experiments", "TestPBR", warning, error ) );
            CHECK( error.find( "--smokeScene" ) != std::string::npos );
        }
        SECTION( "--scene for another project than --smokeProject is an error" )
        {
            Options options;
            options._project = "Games";
            options._scene = "WarScene";
            CHECK_FALSE( ApplySmokeSelection( options, "Rendering Experiments", {}, warning, error ) );
            CHECK_FALSE( error.empty() );
        }
    }

    TEST_CASE( "An explicit project is strict and only the no-flag fallback is persisted", "[startup_launch]" )
    {
        const std::array<std::string_view, 3> available{ "Default", "Games", "Rendering Experiments" };
        Configuration config;

        SECTION( "explicit project is found without falling back" )
        {
            const auto choice = ChooseProject( std::string{ "Rendering Experiments" }, available, config );
            REQUIRE( choice._index.has_value() );
            CHECK( *choice._index == 2u );
            CHECK( config.startupProject == "Default" );
        }
        SECTION( "explicit project that is missing fails instead of falling back" )
        {
            const auto choice = ChooseProject( std::string{ "Nope" }, available, config );
            CHECK_FALSE( choice._index.has_value() );
            CHECK( config.startupProject == "Default" );
            CHECK( choice._error.find( "Nope" ) != std::string::npos );
        }
        SECTION( "project names are matched exactly" )
        {
            CHECK_FALSE( ChooseProject( std::string{ "games" }, available, config )._index.has_value() );
        }
        SECTION( "no flag uses the configured project" )
        {
            config.startupProject = "Games";
            const auto choice = ChooseProject( std::nullopt, available, config );
            REQUIRE( choice._index.has_value() );
            CHECK( *choice._index == 1u );
        }
        SECTION( "no flag and a stale configured project falls back to the first project" )
        {
            platformInitRunListener::PlatformInit();
            const platformInitRunListener::LocalizationScope localization{};
            config.startupProject = "Deleted Project";
            const auto choice = ChooseProject( std::nullopt, available, config );
            REQUIRE( choice._index.has_value() );
            CHECK( *choice._index == 0u );
            CHECK( config.startupProject == "Default" );
        }
        SECTION( "no projects is an error" )
        {
            CHECK_FALSE( ChooseProject( std::nullopt, {}, config )._index.has_value() );
        }
    }

    TEST_CASE( "Saving unrelated dirty configuration does not persist startup overrides", "[startup_launch]" )
    {
        platformInitRunListener::PlatformInit();
        const platformInitRunListener::LocalizationScope localization{};
        TempProject temp;
        std::ofstream{ temp._root / "config.xml" } << "<config><startupProject>Games</startupProject><runtime><enableEditor>false</enableEditor></runtime></config>";
        const ResourcePath directory{ temp._root.string() };
        Configuration config;
        REQUIRE( XML::loadFromXML( config, directory, "config.xml" ) );
        const auto launch = Parse( { "--project=Rendering Experiments", "--scene=TestPBR", "--enableEditor" } );
        REQUIRE( launch._ok );
        const std::array<std::string_view, 2> available{ "Games", "Rendering Experiments" };
        REQUIRE( ChooseProject( launch._options._project, available, config )._index == 1u );
        REQUIRE( ResolveEditorStartup( launch._options._editor, false, true ) == EditorStartup::OPEN );

        config.runtime.frameRateLimit = 37;
        config.changed( true );
        config.save();

        Configuration reloaded;
        REQUIRE( XML::loadFromXML( reloaded, directory, "config.xml" ) );
        CHECK( reloaded.runtime.frameRateLimit == 37 );
        CHECK( reloaded.startupProject == "Games" );
        CHECK_FALSE( reloaded.runtime.enableEditor );
    }

    TEST_CASE( "Allocation tracking defaults off and is read from config.xml", "[startup_launch][allocation][configuration]" )
    {
        platformInitRunListener::PlatformInit();
        const platformInitRunListener::LocalizationScope localization{};
        TempProject temp;
        const ResourcePath directory{ temp._root.string() };

        Configuration defaults;
        CHECK_FALSE( defaults.debug.enableAllocationTracking );

        std::ofstream{ temp._root / "config.xml" } << "<config><debug><enableAllocationTracking>true</enableAllocationTracking></debug></config>";
        Configuration enabled;
        REQUIRE( XML::loadFromXML( enabled, directory, "config.xml" ) );
        CHECK( enabled.debug.enableAllocationTracking );
    }

    TEST_CASE( "Heavy render API debug validation flags default off and round-trip via config.xml", "[startup_launch][configuration]" )
    {
        platformInitRunListener::PlatformInit();
        const platformInitRunListener::LocalizationScope localization{};
        TempProject temp;
        const ResourcePath directory{ temp._root.string() };

        Configuration defaults;
        CHECK_FALSE( defaults.debug.renderer.enableRenderAPIBestPractices );
        CHECK_FALSE( defaults.debug.renderer.enableRenderAPISyncValidation );
        CHECK_FALSE( defaults.debug.renderer.enableSynchronousRenderAPIDebugging );

        std::ofstream{ temp._root / "config.xml" } << "<config></config>";
        Configuration config;
        REQUIRE( XML::loadFromXML( config, directory, "config.xml" ) );
        config.debug.renderer.enableRenderAPIDebugging = true;
        config.debug.renderer.enableRenderAPIBestPractices = true;
        config.debug.renderer.enableRenderAPISyncValidation = true;
        config.debug.renderer.enableSynchronousRenderAPIDebugging = true;
        config.changed( true );
        config.save();

        Configuration reloaded;
        REQUIRE( XML::loadFromXML( reloaded, directory, "config.xml" ) );
        CHECK( reloaded.debug.renderer.enableRenderAPIDebugging );
        CHECK( reloaded.debug.renderer.enableRenderAPIBestPractices );
        CHECK( reloaded.debug.renderer.enableRenderAPISyncValidation );
        CHECK( reloaded.debug.renderer.enableSynchronousRenderAPIDebugging );
    }

    TEST_CASE( "A scene override applies to the initial selection and is strict", "[startup_launch]" )
    {
        const std::array<std::string_view, 3> scenes{ "Alpha", "Default", "TestPBR" };

        SECTION( "override wins over the configured startup scene" )
        {
            const auto choice = ChooseScene( std::string{ "TestPBR" }, scenes, "Alpha", "Default" );
            REQUIRE( choice._index.has_value() );
            CHECK( *choice._index == 2u );
        }
        SECTION( "a later project switch passes no override and uses the configured scene" )
        {
            const auto choice = ChooseScene( std::nullopt, scenes, "Alpha", "Default" );
            REQUIRE( choice._index.has_value() );
            CHECK( *choice._index == 0u );
        }
        SECTION( "no override falls back to Default and then the first scene" )
        {
            CHECK( *ChooseScene( std::nullopt, scenes, "Missing", "Default" )._index == 1u );
            const std::array<std::string_view, 2> noDefault{ "Zeta", "Alpha" };
            CHECK( *ChooseScene( std::nullopt, noDefault, "Missing", "Default" )._index == 0u );
        }
        SECTION( "a missing override fails instead of falling back" )
        {
            const auto choice = ChooseScene( std::string{ "Missing" }, scenes, "Alpha", "Default" );
            CHECK_FALSE( choice._index.has_value() );
            CHECK( choice._error.find( "Missing" ) != std::string::npos );
        }
        SECTION( "a project without scenes is an error" )
        {
            CHECK_FALSE( ChooseScene( std::nullopt, {}, "Alpha", "Default" )._index.has_value() );
        }
    }

    TEST_CASE( "Scene discovery follows engine identity and reports incomplete entries", "[startup_launch]" )
    {
        TempProject project;

        SECTION( "a project without a Scenes folder reports an error without throwing" )
        {
            const SceneDiscovery discovery = DiscoverScenes( project._root );
            CHECK( discovery._scenes.empty() );
            CHECK_FALSE( discovery._error.empty() );
        }
        SECTION( "an unreadable project root reports an error without throwing" )
        {
            const SceneDiscovery discovery = DiscoverScenes( project._root / "does-not-exist" );
            CHECK( discovery._scenes.empty() );
            CHECK_FALSE( discovery._error.empty() );
        }
        SECTION( "folder plus sibling XML is launchable and everything else is reported" )
        {
            project.addScene( "Complete", true );
            project.addScene( "NoXml", false );
            project.addScene( "Deleted", true );
            std::ofstream{ project._root / "Scenes" / "LooseFile.xml" } << "<scene/>";

            const SceneDiscovery discovery = DiscoverScenes( project._root );
            CHECK( discovery._error.find( "LooseFile.xml" ) != std::string::npos );
            CHECK( Find( discovery, "Deleted" ) == nullptr );
            CHECK( Find( discovery, "LooseFile" ) == nullptr );

            const SceneCandidate* complete = Find( discovery, "Complete" );
            REQUIRE( complete != nullptr );
            CHECK( complete->_launchable );

            const SceneCandidate* noXml = Find( discovery, "NoXml" );
            REQUIRE( noXml != nullptr );
            CHECK_FALSE( noXml->_launchable );
            CHECK( noXml->_issue.find( "NoXml.xml" ) != std::string::npos );
        }
        SECTION( "launch dispatch rejects a scene whose XML was removed after discovery" )
        {
            project.addScene( "Complete", true );
            SceneDiscovery discovery = DiscoverScenes( project._root );
            REQUIRE( Find( discovery, "Complete" ) != nullptr );
            REQUIRE( Find( discovery, "Complete" )->_launchable );

            REQUIRE( deleteFile( ResourcePath{ project._root / "Scenes" / "Complete.xml" } ) == FileError::NONE );
            bool launched = false;
            const auto launch = [&]() { launched = true; };
            CHECK_FALSE( Launcher::DispatchLaunchIfSceneAvailable( project._root, "Complete", discovery, launch ) );
            CHECK_FALSE( launched );
            const SceneCandidate* scene = Find( discovery, "Complete" );
            REQUIRE( scene != nullptr );
            CHECK_FALSE( scene->_launchable );
            CHECK( scene->_issue.find( "Complete.xml" ) != std::string::npos );

            std::ofstream{ project._root / "Scenes" / "Complete.xml" } << "<scene/>";
            CHECK( Launcher::DispatchLaunchIfSceneAvailable( project._root, "Complete", discovery, launch ) );
            CHECK( launched );
            REQUIRE( Find( discovery, "Complete" ) != nullptr );
            CHECK( Find( discovery, "Complete" )->_launchable );
        }
#if defined(IS_WINDOWS_BUILD)
        SECTION( "a representable NTFS component can exceed the engine byte limit" )
        {
            std::u8string longUnicode;
            for ( int i = 0; i < 90; ++i )
            {
                longUnicode += u8"\u65E5";
            }
            const std::string longName = Utf8( longUnicode );
            REQUIRE( longName.size() > MAX_NAME_BYTES );
            project.addScene( std::filesystem::path{ longUnicode }, true );

            const SceneDiscovery discovery = DiscoverScenes( project._root );
            CHECK( discovery._error.empty() );

            const SceneCandidate* tooLong = Find( discovery, longName );
            REQUIRE( tooLong != nullptr );
            CHECK_FALSE( tooLong->_launchable );
            CHECK( tooLong->_name == longName );
        }
#endif
        SECTION( "names with punctuation and Unicode are listed untruncated and unchanged" )
        {
            const std::string unicodeName = Utf8( u8"Sc\u00E8ne \u2603 (1)" );
            project.addScene( std::filesystem::path{ u8"Sc\u00E8ne \u2603 (1)" }, true );
            project.addScene( "Name, with = punctuation & spaces", true );

            const SceneDiscovery discovery = DiscoverScenes( project._root );
            const SceneCandidate* unicode = Find( discovery, unicodeName );
            REQUIRE( unicode != nullptr );
            CHECK( unicode->_launchable );
            const SceneCandidate* punctuation = Find( discovery, "Name, with = punctuation & spaces" );
            REQUIRE( punctuation != nullptr );
            CHECK( punctuation->_launchable );
        }
    }
}
