// Copyright (c) 2026 DIVIDE-Studio

#include "UnitTests/unitTestCommon.h"
#include "UnitTests/Test-Platform/TemporaryDirectory.h"

#include "Editor/Widgets/Headers/DockedWindow.h"
#include "Editor/Widgets/Headers/ImGuiExtensions.h"
#include "Platform/File/Headers/FileManagement.h"
#include "Utility/Headers/Localization.h"

#include <imgui.h>
#include <imgui_internal.h>

namespace Divide
{

namespace
{
    struct LocalizationFixture
    {
        LocalizationFixture()
            : _root( "divide-locale" )
            , _previousBasePath( Paths::g_localisationPath )
        {
            platformInitRunListener::PlatformInit();
            _basePath = _root._path / "BaseLocalisation";
            _projectAPath = _root._path / "ProjectA" / "Localisation";
            _projectBPath = _root._path / "ProjectB" / "Localisation";
            REQUIRE( createDirectory( _basePath ) == FileError::NONE );
            REQUIRE( createDirectory( _projectAPath ) == FileError::NONE );
            REQUIRE( createDirectory( _projectBPath ) == FileError::NONE );
            Paths::g_localisationPath = _basePath;
        }

        ~LocalizationFixture()
        {
            Locale::Clear();
            Paths::g_localisationPath = _previousBasePath;
        }

        void writeIni( const ResourcePath& dir, const char* fileName, const std::string_view content ) const
        {
            REQUIRE( writeFile( dir, fileName, content.data(), content.size(), FileType::TEXT ) == FileError::NONE );
        }

        TemporaryDirectory _root;
        ResourcePath _previousBasePath;
        ResourcePath _basePath;
        ResourcePath _projectAPath;
        ResourcePath _projectBPath;
    };
}

TEST_CASE( "Locale loads base strings with and without section prefixes", "[localization]" )
{
    LocalizationFixture fixture;
    fixture.writeIni( fixture._basePath, "enGB.ini",
                      "[Engine]\n"
                      "HELLO = Hello engine\n"
                      "[UI]\n"
                      "BUTTON_OK = OK\n" );

    REQUIRE( Locale::Init() == ErrorCode::NO_ERR );
    CHECK( Locale::IsInitialized() );
    CHECK( std::string_view{ Locale::CurrentLanguage().c_str() } == "enGB" );
    CHECK( std::string_view{ LOCALE_STR( "HELLO" ) } == "[ Engine ] Hello engine" );
    CHECK( std::string_view{ LOCALE_TEXT( "HELLO" ) } == "Hello engine" );
    CHECK( std::string_view{ LOCALE_TEXT( "BUTTON_OK" ) } == "OK" );

    string lookedUp;
    CHECK( Locale::TryGet( "BUTTON_OK", lookedUp, false ) );
    CHECK( lookedUp == "OK" );
    CHECK( Locale::TryGet( "BUTTON_OK", lookedUp, true ) );
    CHECK( lookedUp == "[ UI ] OK" );
    CHECK_FALSE( Locale::TryGet( "DOES_NOT_EXIST", lookedUp, false ) );
}

TEST_CASE( "Locale layers per-project overrides without leaking across project switches", "[localization]" )
{
    LocalizationFixture fixture;
    fixture.writeIni( fixture._basePath, "enGB.ini",
                      "[Engine]\n"
                      "ENGINE_ONLY = Engine value\n"
                      "SHARED_KEY = Engine default\n" );
    fixture.writeIni( fixture._projectAPath, "enGB.ini",
                      "[GameA]\n"
                      "SHARED_KEY = Project A override\n"
                      "GAME_A_KEY = Only in A\n" );
    fixture.writeIni( fixture._projectBPath, "enGB.ini",
                      "[GameB]\n"
                      "GAME_B_KEY = Only in B\n" );

    REQUIRE( Locale::Init() == ErrorCode::NO_ERR );
    CHECK( std::string_view{ LOCALE_TEXT( "ENGINE_ONLY" ) } == "Engine value" );
    CHECK( std::string_view{ LOCALE_TEXT( "SHARED_KEY" ) } == "Engine default" );

    REQUIRE( Locale::SetProjectOverridePath( fixture._projectAPath ) == ErrorCode::NO_ERR );
    CHECK( std::string_view{ LOCALE_TEXT( "ENGINE_ONLY" ) } == "Engine value" );
    CHECK( std::string_view{ LOCALE_TEXT( "SHARED_KEY" ) } == "Project A override" );
    CHECK( std::string_view{ LOCALE_STR( "SHARED_KEY" ) } == "[ GameA ] Project A override" );
    CHECK( std::string_view{ LOCALE_TEXT( "GAME_A_KEY" ) } == "Only in A" );

    // Switching to Project B drops Project A's keys and restores un-overridden engine keys
    REQUIRE( Locale::SetProjectOverridePath( fixture._projectBPath ) == ErrorCode::NO_ERR );
    CHECK( std::string_view{ LOCALE_TEXT( "ENGINE_ONLY" ) } == "Engine value" );
    CHECK( std::string_view{ LOCALE_TEXT( "SHARED_KEY" ) } == "Engine default" );
    CHECK( std::string_view{ LOCALE_TEXT( "GAME_B_KEY" ) } == "Only in B" );
    string missing;
    CHECK_FALSE( Locale::TryGet( "GAME_A_KEY", missing, false ) );

    // Missing project override folder is allowed and keeps engine strings intact
    REQUIRE( Locale::SetProjectOverridePath( fixture._root._path / "NoLocalisationProject" / "Localisation" ) == ErrorCode::NO_ERR );
    CHECK( std::string_view{ LOCALE_TEXT( "ENGINE_ONLY" ) } == "Engine value" );
    CHECK_FALSE( Locale::TryGet( "GAME_B_KEY", missing, false ) );

    Locale::ClearProjectOverridePath();
    CHECK( Locale::ProjectOverridePath().empty() );
    CHECK( std::string_view{ LOCALE_TEXT( "ENGINE_ONLY" ) } == "Engine value" );
}

TEST_CASE( "Locale falls back to default language for untranslated keys and preserves state on missing language", "[localization]" )
{
    LocalizationFixture fixture;
    fixture.writeIni( fixture._basePath, "enGB.ini",
                      "[Engine]\n"
                      "BASE_ONE = One\n"
                      "BASE_TWO = Two\n" );
    fixture.writeIni( fixture._basePath, "frFR.ini",
                      "[Engine]\n"
                      "BASE_ONE = Un\n" );
    fixture.writeIni( fixture._projectAPath, "enGB.ini",
                      "[Game]\n"
                      "GAME_ONE = Play\n"
                      "GAME_TWO = Quit\n" );
    fixture.writeIni( fixture._projectAPath, "frFR.ini",
                      "[Game]\n"
                      "GAME_ONE = Jouer\n" );

    REQUIRE( Locale::Init() == ErrorCode::NO_ERR );
    REQUIRE( Locale::SetProjectOverridePath( fixture._projectAPath ) == ErrorCode::NO_ERR );

    REQUIRE( Locale::ChangeLanguage( "frFR" ) == ErrorCode::NO_ERR );
    CHECK( std::string_view{ Locale::CurrentLanguage().c_str() } == "frFR" );
    CHECK( std::string_view{ LOCALE_TEXT( "BASE_ONE" ) } == "Un" );
    CHECK( std::string_view{ LOCALE_TEXT( "BASE_TWO" ) } == "Two" );
    CHECK( std::string_view{ LOCALE_TEXT( "GAME_ONE" ) } == "Jouer" );
    CHECK( std::string_view{ LOCALE_TEXT( "GAME_TWO" ) } == "Quit" );

    // Changing to a language whose base INI does not exist fails and preserves the previous table
    CHECK( Locale::ChangeLanguage( "zzZZ" ) == ErrorCode::NO_LANGUAGE_INI );
    CHECK( std::string_view{ Locale::CurrentLanguage().c_str() } == "frFR" );
    CHECK( std::string_view{ LOCALE_TEXT( "GAME_ONE" ) } == "Jouer" );
}

TEST_CASE( "Locale handles missing directory or INI cleanly, keeps retired pointers valid, and supports fallbacks", "[localization]" )
{
    LocalizationFixture fixture;

    // Missing base directory must return NO_LANGUAGE_INI without throwing and leave Locale uninitialized
    Paths::g_localisationPath = fixture._root._path / "NonExistentDir";
    CHECK( Locale::Init() == ErrorCode::NO_LANGUAGE_INI );
    CHECK_FALSE( Locale::IsInitialized() );
    CHECK( Locale::CurrentLanguage().empty() );

    // Existing directory with missing enGB.ini must roll back cleanly
    Paths::g_localisationPath = fixture._basePath;
    CHECK( Locale::Init() == ErrorCode::NO_LANGUAGE_INI );
    CHECK_FALSE( Locale::IsInitialized() );

    // Valid init + non-asserting fallback via defaultValue + retired table pointer validity across reloads
    fixture.writeIni( fixture._basePath, "enGB.ini",
                      "[Engine]\n"
                      "LONG_VALUE = A long heap-allocated localisation value exceeding small string optimisation\n" );
    fixture.writeIni( fixture._projectAPath, "enGB.ini",
                      "[GameA]\n"
                      "LONG_VALUE = A different long heap-allocated project override value exceeding small string optimisation\n" );

    REQUIRE( Locale::Init() == ErrorCode::NO_ERR );
    CHECK( std::string_view{ Locale::Get( _ID( "MISSING_WITH_FALLBACK" ), false, "safe fallback" ) } == "safe fallback" );

    const char* const beforeOverride = LOCALE_TEXT( "LONG_VALUE" );
    REQUIRE( Locale::SetProjectOverridePath( fixture._projectAPath ) == ErrorCode::NO_ERR );
    CHECK( std::string_view{ beforeOverride } == "A long heap-allocated localisation value exceeding small string optimisation" );
    CHECK( std::string_view{ LOCALE_TEXT( "LONG_VALUE" ) } == "A different long heap-allocated project override value exceeding small string optimisation" );

    // Repeated Init/Clear cycles remain clean
    Locale::Clear();
    CHECK_FALSE( Locale::IsInitialized() );
    REQUIRE( Locale::Init() == ErrorCode::NO_ERR );
    CHECK( Locale::IsInitialized() );
}

TEST_CASE( "DockedWindow::UpdateLayout migrates legacy pre-localisation ImGui.ini settings to stable ### IDs", "[localization][editor]" )
{
    ImGuiContext* const previous = ImGui::GetCurrentContext();
    ImGuiContext* const context = ImGui::CreateContext();
    ImGui::SetCurrentContext( context );
    SCOPE_EXIT
    {
        ImGui::DestroyContext( context );
        ImGui::SetCurrentContext( previous );
    };

    ImGuiIO& io = ImGui::GetIO();
    io.IniFilename = nullptr;
    io.BackendFlags |= ImGuiBackendFlags_RendererHasTextures;
    io.ConfigFlags |= ImGuiConfigFlags_DockingEnable;
    io.DisplaySize = ImVec2( 1280.f, 720.f );
    io.DeltaTime = 1.f / 60.f;

    constexpr const char* legacySolution = "Solution Explorer";
    constexpr const char* legacyOutput = "Application Output";
    const Str<256> localisedSolution = ImGui::LocalisedLabel( "Explorateur de solution", legacySolution );
    const Str<256> localisedOutput = ImGui::LocalisedLabel( "Sortie d'application", legacyOutput );

    const DockedWindow::DefaultLayoutWindows legacyWindows
    {
        ._content = "Content Explorer",
        ._output = legacyOutput,
        ._solution = legacySolution,
        ._postFX = "PostFX Settings",
        ._properties = "Property Explorer",
        ._preview = "Node Preview",
        ._scene = "Scene View ###AnimatedTitlePlayState",
        ._diagnostics = "Diagnostics",
        ._dayNight = "Day/Night",
        ._material = "Material",
        ._migratePreview = false
    };

    ImGui::NewFrame();
    const ImGuiID dockspaceID = ImHashStr( "Editor" );
    DockedWindow::UpdateLayout( dockspaceID, io.DisplaySize, legacyWindows, true );
    ImGui::EndFrame();

    const ImGuiWindowSettings* const oldSolutionSettings = ImGui::FindWindowSettingsByID( ImHashStr( legacySolution ) );
    const ImGuiWindowSettings* const oldOutputSettings = ImGui::FindWindowSettingsByID( ImHashStr( legacyOutput ) );
    REQUIRE( oldSolutionSettings != nullptr );
    REQUIRE( oldOutputSettings != nullptr );
    const ImGuiID expectedSolutionDock = oldSolutionSettings->DockId;
    const ImGuiID expectedOutputDock = oldOutputSettings->DockId;
    REQUIRE( expectedSolutionDock != 0u );
    REQUIRE( expectedOutputDock != 0u );

    const DockedWindow::DefaultLayoutWindows localisedWindows
    {
        ._content = "Explorateur###Content Explorer",
        ._output = localisedOutput.c_str(),
        ._solution = localisedSolution.c_str(),
        ._postFX = "PostFX###PostFX Settings",
        ._properties = "Proprietes###Property Explorer",
        ._preview = "Apercu###Node Preview",
        ._scene = "Vue Scene ###AnimatedTitlePlayState",
        ._diagnostics = "Diagnostics###Diagnostics",
        ._dayNight = "Jour/Nuit###Day/Night",
        ._material = "Materiau###Material",
        ._migratePreview = false
    };

    ImGui::NewFrame();
    DockedWindow::UpdateLayout( dockspaceID, io.DisplaySize, localisedWindows, false );
    ImGui::EndFrame();

    const ImGuiWindowSettings* const migratedSolution = ImGui::FindWindowSettingsByID( ImHashStr( localisedSolution.c_str() ) );
    const ImGuiWindowSettings* const migratedOutput = ImGui::FindWindowSettingsByID( ImHashStr( localisedOutput.c_str() ) );
    REQUIRE( migratedSolution != nullptr );
    REQUIRE( migratedOutput != nullptr );
    CHECK( migratedSolution->DockId == expectedSolutionDock );
    CHECK( migratedOutput->DockId == expectedOutputDock );
    const ImGuiDockNode* const solutionNode = ImGui::DockBuilderGetNode( expectedSolutionDock );
    REQUIRE( solutionNode != nullptr );
    CHECK( solutionNode->SelectedTabId == ImHashStr( "#TAB", 4, ImHashStr( localisedSolution.c_str() ) ) );
}

} //namespace Divide
