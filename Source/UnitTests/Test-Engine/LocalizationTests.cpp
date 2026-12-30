// Copyright (c) 2026 DIVIDE-Studio

#include "UnitTests/unitTestCommon.h"
#include "UnitTests/Test-Platform/TemporaryDirectory.h"

#include "Core/Memory/Headers/FrameFormat.h"
#include "Editor/Widgets/Headers/DockedWindow.h"
#include "Editor/Widgets/Headers/ImGuiExtensions.h"
#include "Platform/File/Headers/FileManagement.h"
#include "Utility/Headers/Localization.h"

#include <imgui.h>
#include <imgui_internal.h>

#include <iostream>
#include <unordered_map>
#include <unordered_set>

namespace Divide
{

namespace
{
    struct LocalizationFixture
    {
        LocalizationFixture()
            : _root( "divide-locale" )
        {
            platformInitRunListener::PlatformInit();
            _previousBasePath = Paths::g_localisationPath;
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

    [[nodiscard]] std::string_view TrimLine( std::string_view view ) noexcept
    {
        while ( !view.empty() && ( view.front() == ' ' || view.front() == '\t' || view.front() == '\r' ) )
        {
            view.remove_prefix( 1u );
        }
        while ( !view.empty() && ( view.back() == ' ' || view.back() == '\t' || view.back() == '\r' ) )
        {
            view.remove_suffix( 1u );
        }
        return view;
    }

    void ParseIniKeys( const ResourcePath& iniFile,
                       std::unordered_set<std::string>& keysOut,
                       std::vector<std::string>& duplicateErrorsOut )
    {
        std::string contents;
        REQUIRE( readFile( iniFile, FileType::TEXT, contents ) == FileError::NONE );

        bool inMultiline = false;
        std::string multilineTag;
        size_t pos = 0u;
        size_t lineNumber = 0u;
        while ( pos < contents.size() )
        {
            size_t end = contents.find( '\n', pos );
            if ( end == std::string::npos )
            {
                end = contents.size();
            }
            ++lineNumber;
            std::string_view rawLine = std::string_view{ contents }.substr( pos, end - pos );
            if ( !rawLine.empty() && rawLine.back() == '\r' )
            {
                rawLine.remove_suffix( 1u );
            }
            pos = end < contents.size() ? end + 1u : contents.size();

            if ( inMultiline )
            {
                if ( rawLine == multilineTag )
                {
                    inMultiline = false;
                    multilineTag.clear();
                }
                continue;
            }

            const std::string_view line = TrimLine( rawLine );
            if ( line.empty() || line.front() == ';' || line.front() == '#' || line.front() == '[' )
            {
                continue;
            }

            const size_t eq = line.find( '=' );
            REQUIRE( eq != std::string_view::npos );
            const std::string key{ TrimLine( line.substr( 0u, eq ) ) };
            if ( !keysOut.insert( key ).second )
            {
                duplicateErrorsOut.push_back( std::string{ iniFile.string().c_str() } + ":" + std::to_string( lineNumber ) + ": duplicate key " + key );
            }

            const std::string_view value = TrimLine( line.substr( eq + 1u ) );
            if ( value.starts_with( "<<<" ) )
            {
                multilineTag = std::string{ TrimLine( value.substr( 3u ) ) };
                inMultiline = true;
            }
        }
        CHECK_FALSE( inMultiline );
    }

    [[nodiscard]] bool IsIdentifierChar( const char ch ) noexcept
    {
        return ( ch >= 'a' && ch <= 'z' ) || ( ch >= 'A' && ch <= 'Z' ) || ( ch >= '0' && ch <= '9' ) || ch == '_';
    }

    /// Extracts the first quoted string literal starting at or after pos (skipping whitespace), returning empty if not a literal.
    [[nodiscard]] std::string ExtractQuotedLiteralAfter( const std::string_view text, const size_t startPos, const bool allowSingleQuotes )
    {
        size_t p = startPos;
        while ( p < text.size() && ( text[p] == ' ' || text[p] == '\t' || text[p] == '\r' || text[p] == '\n' ) )
        {
            ++p;
        }
        if ( p >= text.size() )
        {
            return {};
        }
        const char quote = text[p];
        if ( quote != '"' && !( allowSingleQuotes && quote == '\'' ) )
        {
            return {};
        }
        ++p;
        const size_t contentStart = p;
        while ( p < text.size() && text[p] != quote )
        {
            if ( text[p] == '\\' && p + 1u < text.size() )
            {
                p += 2u;
                continue;
            }
            ++p;
        }
        if ( p >= text.size() )
        {
            return {};
        }
        return std::string{ text.substr( contentStart, p - contentStart ) };
    }

    void CollectCallLiteralKeys( const std::string_view line,
                                 const std::string_view token,
                                 const bool allowSingleQuotes,
                                 std::vector<std::string>& keysOut )
    {
        size_t searchPos = 0u;
        while ( ( searchPos = line.find( token, searchPos ) ) != std::string_view::npos )
        {
            if ( searchPos > 0u && IsIdentifierChar( line[searchPos - 1u] ) )
            {
                searchPos += token.size();
                continue;
            }
            const std::string key = ExtractQuotedLiteralAfter( line, searchPos + token.size(), allowSingleQuotes );
            if ( !key.empty() )
            {
                keysOut.push_back( key );
            }
            searchPos += token.size();
        }
    }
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

TEST_CASE( "Locale::Get never asserts before Init, after Clear, or on missing keys, and teardown skips reload", "[localization]" )
{
    LocalizationFixture fixture;

    // Before Init(): returns defaultValue when given, otherwise placeholder without asserting
    CHECK( std::string_view{ Locale::Get( _ID( "ANY_KEY" ), false, "fallback text" ) } == "fallback text" );
    CHECK( std::string_view{ LOCALE_TEXT( "UNINITIALIZED_KEY" ) } == Locale::MISSING_KEY_PLACEHOLDER );
    CHECK( std::string_view{ LOCALE_STR( "UNINITIALIZED_KEY" ) } == Locale::MISSING_KEY_PLACEHOLDER );

    fixture.writeIni( fixture._basePath, "enGB.ini",
                      "[Engine]\n"
                      "PRESENT_KEY = Present value\n" );
    fixture.writeIni( fixture._projectAPath, "enGB.ini",
                      "[Game]\n"
                      "PROJECT_ONLY_KEY = Project value\n" );

    REQUIRE( Locale::Init() == ErrorCode::NO_ERR );

    // Missing key (e.g. a scene key without its project override loaded) logs once and returns placeholder
    CHECK( std::string_view{ LOCALE_TEXT( "PROJECT_ONLY_KEY" ) } == Locale::MISSING_KEY_PLACEHOLDER );
    CHECK( std::string_view{ LOCALE_STR( "PROJECT_ONLY_KEY" ) } == Locale::MISSING_KEY_PLACEHOLDER );

    // ClearProjectOverridePath(false) clears path without reloading or firing language callbacks
    REQUIRE( Locale::SetProjectOverridePath( fixture._projectAPath ) == ErrorCode::NO_ERR );
    CHECK( std::string_view{ LOCALE_TEXT( "PROJECT_ONLY_KEY" ) } == "Project value" );

    U32 callbackCount = 0u;
    Locale::SetChangeLanguageCallback( [&callbackCount]( std::string_view ) { ++callbackCount; } );
    Locale::ClearProjectOverridePath( false );
    CHECK( Locale::ProjectOverridePath().empty() );
    CHECK( callbackCount == 0u );

    // Oversized key is rejected before hashing
    string out;
    const std::string hugeKey( Locale::MAX_KEY_LENGTH + 64u, 'K' );
    CHECK_FALSE( Locale::TryGet( hugeKey, out, false ) );

    // After Clear(): safe fallback and placeholder
    Locale::Clear();
    CHECK( std::string_view{ Locale::Get( _ID( "PRESENT_KEY" ), false, "after clear" ) } == "after clear" );
    CHECK( std::string_view{ LOCALE_TEXT( "PRESENT_KEY" ) } == Locale::MISSING_KEY_PLACEHOLDER );
}

TEST_CASE( "StringFormat and FrameFormat catch fmt::format_error and return the unformatted string", "[localization]" )
{
    platformInitRunListener::PlatformInit();

    // Proves fmt::format_error arrives in both Util::detail::vformat and FrameVFormat (never aborts).
    CHECK( Util::StringFormat( "{:+}", "text" ) == "{:+}" );
    CHECK( Util::StringFormat( "{:.3}", 42 ) == "{:.3}" );
    CHECK( Util::StringFormat( "Items: {} of {}", 1 ) == "Items: {} of {}" );
    CHECK( Util::StringFormat( "Lone {", 1 ) == "Lone {" );

    string formatted;
    Util::StringFormatTo( formatted, "Bad {:+}", "text" );
    CHECK( formatted == "Bad {:+}" );

    CHECK( Util::FrameFormat( "{:+}", "text" ) == "{:+}" );
    CHECK( Util::FrameFormat( "{:.3}", 42 ) == "{:.3}" );
    CHECK( Util::FrameFormat( "Items: {} of {}", 1 ) == "Items: {} of {}" );
    CHECK( Util::FrameFormat( "Lone {", 1 ) == "Lone {" );
}

TEST_CASE( "Locale checks exact placeholder tokens, allows plain percent text, escapes section braces, and rejects oversized keys and half-written files", "[localization]" )
{
    LocalizationFixture fixture;
    fixture.writeIni( fixture._basePath, "enGB.ini",
                      "[Engine]\n"
                      "FMT_ONE = Hello {}\n"
                      "FMT_FLOAT = Frame {:.2f} ms\n"
                      "PRINTF_INT = Count: %u\n"
                      "PRINTF_STR = Name: %s\n"
                      "PRINTF_PAIR = Item %d: %s\n"
                      "PLAIN_TEXT = Half as many\n"
                      "PLAIN_NEARER = Half as far\n"
                      "PLAIN_PERCENT = Red: 25% or more over budget\n"
                      "PRINTF_WRITE = Total: %u\n"
                      "PRINTF_SPACE = Size: %d\n"
                      "ESCAPED_FMT = Prefix {{literal}} {}\n"
                      "ESCAPED_PCT = Progress 100%% done: %u\n"
                      "[UI {}]\n"
                      "BRACE_SECTION_KEY = Value {}\n" );

    // Translation with valid overrides + every invalid case
    fixture.writeIni( fixture._basePath, "frFR.ini",
                      "[Engine]\n"
                      "FMT_ONE = Bonjour {:2000000000}\n"  // mismatched fmt token
                      "FMT_FLOAT = Image {:s} ms\n"       // mismatched fmt token
                      "PRINTF_INT = Nombre: %hhu\n"       // mismatched printf length modifier
                      "PRINTF_STR = Nom: %Ls\n"           // mismatched printf length modifier
                      "PRINTF_PAIR = Objet %s: %d\n"      // swapped printf token order
                      "PLAIN_TEXT = 50% fewer\n"          // plain text (0 % in base): literal % allowed
                      "PLAIN_NEARER = 50% nearer\n"       // plain text: "% n" is not a conversion
                      "PLAIN_PERCENT = Rouge : 25% de plus\n" // plain base with its own literal %
                      "PRINTF_WRITE = Total : %u%n\n"     // %n next to a real conversion
                      "PRINTF_SPACE = Taille : % d\n"     // added space flag
                      "ESCAPED_FMT = {{ok}} {}\n"         // valid escaped {{ }} + matching {}
                      "ESCAPED_PCT = 100%% fini: %u\n"    // valid escaped %% + matching %u
                      "LONE_BRACE = Broken {\n" );        // lone "{"

    REQUIRE( Locale::Init() == ErrorCode::NO_ERR );

    // Section containing braces formats cleanly through a real prefixed Console::printfn call
    {
        std::streambuf* const prevOut = std::cout.rdbuf();
        std::streambuf* const prevErr = std::cerr.rdbuf();
#if defined(IS_WINDOWS_BUILD)
        constexpr std::string_view nullDevice = "NUL";
#else
        constexpr std::string_view nullDevice = "/dev/null";
#endif
        const bool prevPrintStd = Console::IsFlagSet( Console::Flags::PRINT_TO_STD_CONSOLE );
        const bool prevOutput   = Console::IsFlagSet( Console::Flags::ENABLE_OUTPUT );
        Console::Start( ResourcePath{}, nullDevice, nullDevice, false );
        std::cout.rdbuf( prevOut );
        std::cerr.rdbuf( prevErr );
        Console::ToggleFlag( Console::Flags::PRINT_TO_STD_CONSOLE, false );
        Console::ToggleFlag( Console::Flags::ENABLE_OUTPUT, true );

        string capturedLog;
        size_t callbackID = Console::BindConsoleOutput( [&capturedLog]( const Console::OutputEntry& entry )
        {
            if ( entry._text.find( "Value 42" ) != string::npos )
            {
                capturedLog = entry._text;
            }
        } );
        SCOPE_EXIT
        {
            Console::Flush();
            [[maybe_unused]] const bool unbound = Console::UnbindConsoleOutput( callbackID );
            Console::Stop();
            std::cout.rdbuf( prevOut );
            std::cerr.rdbuf( prevErr );
            Console::ToggleFlag( Console::Flags::PRINT_TO_STD_CONSOLE, prevPrintStd );
            Console::ToggleFlag( Console::Flags::ENABLE_OUTPUT, prevOutput );
        };
        Console::printfn( LOCALE_STR( "BRACE_SECTION_KEY" ), 42 );
        Console::Flush();
        CHECK( capturedLog.find( "[ UI {} ] Value 42" ) != string::npos );
    }

    REQUIRE( Locale::ChangeLanguage( "frFR" ) == ErrorCode::NO_ERR );

    // Mismatched entries keep the lower (enGB) layer's text
    CHECK( std::string_view{ LOCALE_TEXT( "FMT_ONE" ) } == "Hello {}" );
    CHECK( std::string_view{ LOCALE_TEXT( "FMT_FLOAT" ) } == "Frame {:.2f} ms" );
    CHECK( std::string_view{ LOCALE_TEXT( "PRINTF_INT" ) } == "Count: %u" );
    CHECK( std::string_view{ LOCALE_TEXT( "PRINTF_STR" ) } == "Name: %s" );
    CHECK( std::string_view{ LOCALE_TEXT( "PRINTF_PAIR" ) } == "Item %d: %s" );
    // Plain text override with "50% fewer" and valid escaped entries succeed
    CHECK( std::string_view{ LOCALE_TEXT( "PLAIN_TEXT" ) } == "50% fewer" );
    CHECK( std::string_view{ LOCALE_TEXT( "PLAIN_NEARER" ) } == "50% nearer" );
    CHECK( std::string_view{ LOCALE_TEXT( "PLAIN_PERCENT" ) } == "Rouge : 25% de plus" );
    CHECK( std::string_view{ LOCALE_TEXT( "PRINTF_WRITE" ) } == "Total: %u" );
    CHECK( std::string_view{ LOCALE_TEXT( "PRINTF_SPACE" ) } == "Size: %d" );
    CHECK( std::string_view{ LOCALE_TEXT( "ESCAPED_FMT" ) } == "{{ok}} {}" );
    CHECK( std::string_view{ LOCALE_TEXT( "ESCAPED_PCT" ) } == "100%% fini: %u" );
    // New entry with lone "{" is rejected
    string value;
    CHECK_FALSE( Locale::TryGet( "LONE_BRACE", value, false ) );

    // Project overrides undergo the same validation, and oversized keys are skipped without blocking later keys
    const std::string oversizedKey( Locale::MAX_KEY_LENGTH + 32u, 'X' );
    const std::string projectAIni =
        "[Game]\n"
        "FMT_ONE = Too many {} {}\n"
        "PRINTF_INT = Wrong %zu\n"
        "PLAIN_TEXT = 50% fewer\n"
        "ESCAPED_PCT = 100%% ok: %u\n"
        "NEW_BAD_BRACE = Unclosed {\n"
        + oversizedKey + " = Should be skipped\n"
        "AFTER_OVERSIZED_KEY = Loaded after skip\n";
    fixture.writeIni( fixture._projectAPath, "enGB.ini", projectAIni );

    REQUIRE( Locale::ChangeLanguage( "enGB" ) == ErrorCode::NO_ERR );
    REQUIRE( Locale::SetProjectOverridePath( fixture._projectAPath ) == ErrorCode::NO_ERR );
    CHECK( std::string_view{ LOCALE_TEXT( "FMT_ONE" ) } == "Hello {}" );
    CHECK( std::string_view{ LOCALE_TEXT( "PRINTF_INT" ) } == "Count: %u" );
    CHECK( std::string_view{ LOCALE_TEXT( "PLAIN_TEXT" ) } == "50% fewer" );
    CHECK( std::string_view{ LOCALE_TEXT( "ESCAPED_PCT" ) } == "100%% ok: %u" );
    CHECK( std::string_view{ LOCALE_TEXT( "AFTER_OVERSIZED_KEY" ) } == "Loaded after skip" );
    CHECK_FALSE( Locale::TryGet( "NEW_BAD_BRACE", value, false ) );
    CHECK_FALSE( Locale::TryGet( oversizedKey, value, false ) );

    // Half-written project file (unterminated multiline block) keeps lower engine layer intact
    fixture.writeIni( fixture._projectBPath, "enGB.ini",
                      "[Game]\n"
                      "PLAIN_TEXT = Valid before crash\n"
                      "HALF_MULTILINE = <<<MULTILINE_TAG\n"
                      "This block never closes" );
    REQUIRE( Locale::SetProjectOverridePath( fixture._projectBPath ) == ErrorCode::NO_ERR );
    CHECK( std::string_view{ LOCALE_TEXT( "PLAIN_TEXT" ) } == "Half as many" );
    CHECK_FALSE( Locale::TryGet( "HALF_MULTILINE", value, false ) );

    // Half-written base file during reload preserves the previously loaded working table
    fixture.writeIni( fixture._basePath, "enGB.ini",
                      "[Engine]\n"
                      "FMT_ONE = Hello {}\n"
                      "TRUNCATED_KEY_WITHOUT_EQUALS" );
    CHECK( Locale::ChangeLanguage( "enGB" ) == ErrorCode::NO_LANGUAGE_INI );
    CHECK( std::string_view{ LOCALE_TEXT( "FMT_ONE" ) } == "Hello {}" );
}

TEST_CASE( "All localisation keys referenced in source and scripts exist in enGB.ini", "[localization]" )
{
    platformInitRunListener::PlatformInit();

    const ResourcePath engineIni = Paths::g_localisationPath / "enGB.ini";
    std::unordered_set<std::string> engineKeys;
    std::vector<std::string> duplicateErrors;
    ParseIniKeys( engineIni, engineKeys, duplicateErrors );
    REQUIRE( engineKeys.size() > 500u );

    // Load project override INI key sets (e.g. Projects/Games/Localisation/enGB.ini)
    std::unordered_map<std::string, std::unordered_set<std::string>> projectKeysByName;
    vector<DirectoryEntry> projectEntries;
    REQUIRE( listDirectory( Paths::g_projectsLocation, false, projectEntries ) == FileError::NONE );
    for ( const DirectoryEntry& entry : projectEntries )
    {
        if ( entry._type != FileSystemEntryType::DIRECTORY )
        {
            continue;
        }
        const std::string projectName{ entry._path.string().c_str() };
        const ResourcePath projectIni = Paths::g_projectsLocation / entry._path / Paths::g_projectLocalisationLocation / "enGB.ini";
        if ( fileExists( projectIni ) )
        {
            ParseIniKeys( projectIni, projectKeysByName[projectName], duplicateErrors );
        }
    }

    for ( const std::string& dup : duplicateErrors )
    {
        FAIL_CHECK( dup );
    }

    // Verify all shipped enGB.ini files pass runtime Locale format/structure validation with zero dropped keys
    {
        const platformInitRunListener::LocalizationScope scope{};
        string loadedValue;
        for ( const std::string& key : engineKeys )
        {
            INFO( "Engine key rejected by Locale loader: " << key );
            CHECK( Locale::TryGet( key, loadedValue, false ) );
        }
        for ( const auto& [projectName, projectKeys] : projectKeysByName )
        {
            const ResourcePath overrideDir = Paths::g_projectsLocation / projectName / Paths::g_projectLocalisationLocation;
            REQUIRE( Locale::SetProjectOverridePath( overrideDir ) == ErrorCode::NO_ERR );
            for ( const std::string& key : projectKeys )
            {
                INFO( "Project [" << projectName << "] key rejected by Locale loader: " << key );
                CHECK( Locale::TryGet( key, loadedValue, false ) );
            }
        }
        Locale::ClearProjectOverridePath( false );
    }

    // Scan first-party C++ sources under Source/ (excluding UnitTests/ and ThirdParty/)
    const ResourcePath sourceRoot{ "Source" };
    vector<DirectoryEntry> sourceFiles;
    REQUIRE( listDirectory( sourceRoot, true, sourceFiles ) == FileError::NONE );

    size_t filesScanned = 0u;
    size_t keysChecked = 0u;
    std::vector<std::string> missingKeys;

    for ( const DirectoryEntry& entry : sourceFiles )
    {
        if ( entry._type != FileSystemEntryType::FILE )
        {
            continue;
        }
        std::string relativePath{ entry._path.string().c_str() };
        std::replace( relativePath.begin(), relativePath.end(), '\\', '/' );
        if ( relativePath.starts_with( "UnitTests/" ) || relativePath.starts_with( "ThirdParty/" ) )
        {
            continue;
        }
        if ( !relativePath.ends_with( ".cpp" ) && !relativePath.ends_with( ".h" ) && !relativePath.ends_with( ".inl" ) )
        {
            continue;
        }

        const FileNameAndPath location = splitPathToNameAndLocation( sourceRoot / entry._path );
        std::string contents;
        const FileError readErr = readFile( location._path, location._fileName.c_str(), FileType::TEXT, contents );
        if ( readErr == FileError::FILE_EMPTY )
        {
            ++filesScanned;
            continue;
        }
        REQUIRE( readErr == FileError::NONE );
        ++filesScanned;

        const bool isWarScene = relativePath.starts_with( "Scenes/WarScene/" );
        const bool usesLocaleGet = contents.find( "Locale::Get" ) != std::string::npos;

        bool inLocaleKeyTable = false;
        size_t pos = 0u;
        size_t lineNumber = 0u;
        while ( pos < contents.size() )
        {
            size_t end = contents.find( '\n', pos );
            if ( end == std::string::npos )
            {
                end = contents.size();
            }
            ++lineNumber;
            std::string_view line = std::string_view{ contents }.substr( pos, end - pos );
            pos = end < contents.size() ? end + 1u : contents.size();

            // Strip single-line comments outside string literals
            bool inStr = false;
            for ( size_t c = 0u; c + 1u < line.size(); ++c )
            {
                if ( line[c] == '"' && ( c == 0u || line[c - 1u] != '\\' ) )
                {
                    inStr = !inStr;
                }
                else if ( !inStr && line[c] == '/' && line[c + 1u] == '/' )
                {
                    line = line.substr( 0u, c );
                    break;
                }
            }

            const std::string_view trimmed = TrimLine( line );
            if ( trimmed.starts_with( "#define LOCALE_STR" ) ||
                 trimmed.starts_with( "#define LOCALE_TEXT" ) ||
                 trimmed.starts_with( "#define PM_TEXT" ) ||
                 trimmed.starts_with( "#define PM_FORMAT" ) )
            {
                continue;
            }

            std::vector<std::string> lineKeys;
            CollectCallLiteralKeys( line, "LOCALE_STR(", false, lineKeys );
            CollectCallLiteralKeys( line, "LOCALE_TEXT(", false, lineKeys );
            CollectCallLiteralKeys( line, "PM_TEXT(", false, lineKeys );
            CollectCallLiteralKeys( line, "PM_FORMAT(", false, lineKeys );
            CollectCallLiteralKeys( line, "Locale::TryGet(", false, lineKeys );

            if ( usesLocaleGet )
            {
                if ( line.find( "_KEYS[]" ) != std::string_view::npos )
                {
                    inLocaleKeyTable = true;
                }
                if ( inLocaleKeyTable ||
                     line.find( "Locale::Get(" ) != std::string_view::npos ||
                     line.find( "localeKey" ) != std::string_view::npos ||
                     line.find( "_labelKey" ) != std::string_view::npos ||
                     line.find( "_tooltipKey" ) != std::string_view::npos )
                {
                    CollectCallLiteralKeys( line, "_ID(", false, lineKeys );
                }
                if ( inLocaleKeyTable && line.find( "};" ) != std::string_view::npos )
                {
                    inLocaleKeyTable = false;
                }
            }

            for ( const std::string& key : lineKeys )
            {
                ++keysChecked;
                bool found = engineKeys.contains( key );
                if ( !found && isWarScene )
                {
                    const auto gamesIt = projectKeysByName.find( "Games" );
                    found = gamesIt != projectKeysByName.end() && gamesIt->second.contains( key );
                }
                if ( !found )
                {
                    missingKeys.push_back( "Source/" + relativePath + ":" + std::to_string( lineNumber ) + ": " + key );
                }
            }
        }
    }

    // Scan Luau/Lua scripts under Projects/ for getLocaleString("KEY")
    vector<DirectoryEntry> projectFiles;
    REQUIRE( listDirectory( Paths::g_projectsLocation, true, projectFiles ) == FileError::NONE );
    for ( const DirectoryEntry& entry : projectFiles )
    {
        if ( entry._type != FileSystemEntryType::FILE )
        {
            continue;
        }
        std::string relativePath{ entry._path.string().c_str() };
        std::replace( relativePath.begin(), relativePath.end(), '\\', '/' );
        if ( !relativePath.ends_with( ".luau" ) && !relativePath.ends_with( ".lua" ) )
        {
            continue;
        }

        const size_t slashPos = relativePath.find( '/' );
        const std::string projectName = slashPos == std::string::npos ? std::string{} : relativePath.substr( 0u, slashPos );
        const FileNameAndPath location = splitPathToNameAndLocation( Paths::g_projectsLocation / entry._path );
        std::string contents;
        const FileError readErr = readFile( location._path, location._fileName.c_str(), FileType::TEXT, contents );
        if ( readErr == FileError::FILE_EMPTY )
        {
            ++filesScanned;
            continue;
        }
        REQUIRE( readErr == FileError::NONE );
        ++filesScanned;

        size_t pos = 0u;
        size_t lineNumber = 0u;
        while ( pos < contents.size() )
        {
            size_t end = contents.find( '\n', pos );
            if ( end == std::string::npos )
            {
                end = contents.size();
            }
            ++lineNumber;
            const std::string_view line = std::string_view{ contents }.substr( pos, end - pos );
            pos = end < contents.size() ? end + 1u : contents.size();

            std::vector<std::string> lineKeys;
            CollectCallLiteralKeys( line, "getLocaleString(", true, lineKeys );
            for ( const std::string& key : lineKeys )
            {
                ++keysChecked;
                bool found = engineKeys.contains( key );
                if ( !found && !projectName.empty() )
                {
                    const auto projIt = projectKeysByName.find( projectName );
                    found = projIt != projectKeysByName.end() && projIt->second.contains( key );
                }
                if ( !found )
                {
                    missingKeys.push_back( "Projects/" + relativePath + ":" + std::to_string( lineNumber ) + ": " + key );
                }
            }
        }
    }

    CHECK( filesScanned > 50u );
    CHECK( keysChecked > 500u );
    for ( const std::string& missing : missingKeys )
    {
        FAIL_CHECK( "Missing localisation key: " << missing );
    }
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
