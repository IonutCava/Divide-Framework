// Copyright (c) 2026 DIVIDE-Studio
#include "Headers/Localization.h"

#include "Platform/File/Headers/FileManagement.h"
#include "Platform/File/Headers/FileUpdateMonitor.h"

#include <SimpleIni.h>

namespace Divide::Locale
{

namespace detail
{
    static const ResourcePath g_emptyPath{};

    static std::atomic_bool g_init{ false };
    static bool g_fileWatcher = false;

    static SharedMutex g_stateMutex{};
    static LanguageData_uptr g_data = nullptr;

    static Mutex g_loggedIssuesMutex{};
    static std::unordered_set<U64> g_loggedIssues{};

    /// External modification monitoring system
    static std::unique_ptr<FW::FileWatcher> g_LanguageFileWatcher = nullptr;
    static std::optional<FW::WatchID> g_projectWatchID = std::nullopt;

    enum class FmtPlaceholderKind : U8
    {
        ANY = 0u,
        STRING,
        CHAR,
        INT,
        FLOAT,
        POINTER
    };

    struct FmtPlaceholder
    {
        I32 _explicitIndex{ -1 };
        FmtPlaceholderKind _kind{ FmtPlaceholderKind::ANY };

        [[nodiscard]] bool operator==( const FmtPlaceholder& ) const noexcept = default;
    };

    enum class PrintfPlaceholderKind : U8
    {
        SIGNED_INT = 0u,
        SIGNED_LONG,
        SIGNED_LLONG,
        SIGNED_SIZE,
        UNSIGNED_INT,
        UNSIGNED_LONG,
        UNSIGNED_LLONG,
        UNSIGNED_SIZE,
        DOUBLE,
        LONG_DOUBLE,
        CHAR,
        STRING,
        WSTRING,
        POINTER
    };

    struct FormatSignature
    {
        vector<FmtPlaceholder> _fmt{};
        vector<PrintfPlaceholderKind> _printf{};
        bool _hasMalformedPercent{ false };
    };

    [[nodiscard]] bool RecordIssueOnce( const U64 issueHash )
    {
        LockGuard<Mutex> lock( g_loggedIssuesMutex );
        return g_loggedIssues.insert( issueHash ).second;
    }

    void ClearLoggedIssues()
    {
        LockGuard<Mutex> lock( g_loggedIssuesMutex );
        g_loggedIssues.clear();
    }

    [[nodiscard]] std::string_view TrimAsciiWhitespace( std::string_view view ) noexcept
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

    /// Rejects corrupt or half-written INI files (NUL bytes, unterminated <<<TAG blocks,
    /// unclosed [Section] headers, or truncated lines missing '=').
    [[nodiscard]] bool ValidateRawIniStructure( const std::string_view rawData ) noexcept
    {
        if ( rawData.find( '\0' ) != std::string_view::npos )
        {
            return false;
        }

        // Skip optional UTF-8 BOM
        size_t pos = 0u;
        if ( rawData.size() >= 3u &&
             static_cast<unsigned char>( rawData[0] ) == 0xEFu &&
             static_cast<unsigned char>( rawData[1] ) == 0xBBu &&
             static_cast<unsigned char>( rawData[2] ) == 0xBFu )
        {
            pos = 3u;
        }

        bool inMultiline = false;
        std::string_view multilineTag{};

        while ( pos < rawData.size() )
        {
            size_t lineEnd = rawData.find( '\n', pos );
            if ( lineEnd == std::string_view::npos )
            {
                lineEnd = rawData.size();
            }

            std::string_view rawLine = rawData.substr( pos, lineEnd - pos );
            if ( !rawLine.empty() && rawLine.back() == '\r' )
            {
                rawLine.remove_suffix( 1u );
            }
            pos = lineEnd < rawData.size() ? lineEnd + 1u : rawData.size();

            if ( inMultiline )
            {
                if ( rawLine == multilineTag )
                {
                    inMultiline = false;
                    multilineTag = {};
                }
                continue;
            }

            const std::string_view trimmed = TrimAsciiWhitespace( rawLine );
            if ( trimmed.empty() || trimmed.front() == ';' || trimmed.front() == '#' )
            {
                continue;
            }

            if ( trimmed.front() == '[' )
            {
                if ( trimmed.size() <= 2u || trimmed.back() != ']' )
                {
                    return false;
                }
                continue;
            }

            const size_t eqPos = trimmed.find( '=' );
            if ( eqPos == std::string_view::npos || eqPos == 0u )
            {
                return false;
            }

            const std::string_view value = TrimAsciiWhitespace( trimmed.substr( eqPos + 1u ) );
            if ( value.starts_with( "<<<" ) )
            {
                const std::string_view tag = TrimAsciiWhitespace( value.substr( 3u ) );
                if ( tag.empty() )
                {
                    return false;
                }
                inMultiline = true;
                multilineTag = tag;
            }
        }

        return !inMultiline;
    }

    [[nodiscard]] bool ParseFmtFormatSpec( const std::string_view spec, FmtPlaceholderKind& kindOut ) noexcept
    {
        kindOut = FmtPlaceholderKind::ANY;
        if ( spec.empty() )
        {
            return true;
        }

        const auto isAlign = []( const char ch ) noexcept
        {
            return ch == '<' || ch == '>' || ch == '^';
        };
        const auto isDigit = []( const char ch ) noexcept
        {
            return ch >= '0' && ch <= '9';
        };

        size_t p = 0u;
        if ( p + 1u < spec.size() && isAlign( spec[p + 1u] ) )
        {
            p += 2u;
        }
        else if ( isAlign( spec[p] ) )
        {
            ++p;
        }

        if ( p < spec.size() && ( spec[p] == '+' || spec[p] == '-' || spec[p] == ' ' ) )
        {
            ++p;
        }
        if ( p < spec.size() && spec[p] == '#' )
        {
            ++p;
        }
        if ( p < spec.size() && spec[p] == '0' )
        {
            ++p;
        }
        while ( p < spec.size() && isDigit( spec[p] ) )
        {
            ++p;
        }
        if ( p < spec.size() && spec[p] == '.' )
        {
            ++p;
            const size_t digitsStart = p;
            while ( p < spec.size() && isDigit( spec[p] ) )
            {
                ++p;
            }
            if ( p == digitsStart )
            {
                return false;
            }
        }
        if ( p < spec.size() && spec[p] == 'L' )
        {
            ++p;
        }
        if ( p < spec.size() )
        {
            switch ( spec[p] )
            {
                case 's': kindOut = FmtPlaceholderKind::STRING; break;
                case 'c': kindOut = FmtPlaceholderKind::CHAR; break;
                case 'd':
                case 'b':
                case 'B':
                case 'o':
                case 'x':
                case 'X': kindOut = FmtPlaceholderKind::INT; break;
                case 'f':
                case 'F':
                case 'e':
                case 'E':
                case 'g':
                case 'G':
                case 'a':
                case 'A': kindOut = FmtPlaceholderKind::FLOAT; break;
                case 'p': kindOut = FmtPlaceholderKind::POINTER; break;
                default: return false;
            }
            ++p;
        }

        return p == spec.size();
    }

    /// Parses both fmt ({...}) and printf (%...) placeholders and rejects malformed fmt syntax or %n.
    [[nodiscard]] bool ExtractFormatSignature( const std::string_view text, FormatSignature& out )
    {
        out = {};

        // 1. Validate and extract fmt {} placeholders
        bool sawAutoIndex = false;
        bool sawManualIndex = false;
        for ( size_t i = 0u; i < text.size(); )
        {
            if ( text[i] == '{' )
            {
                if ( i + 1u < text.size() && text[i + 1u] == '{' )
                {
                    i += 2u;
                    continue;
                }

                size_t closePos = std::string_view::npos;
                for ( size_t j = i + 1u; j < text.size(); ++j )
                {
                    if ( text[j] == '{' )
                    {
                        return false;
                    }
                    if ( text[j] == '}' )
                    {
                        closePos = j;
                        break;
                    }
                }
                if ( closePos == std::string_view::npos )
                {
                    return false;
                }

                const std::string_view inside = text.substr( i + 1u, closePos - ( i + 1u ) );
                const size_t colonPos = inside.find( ':' );
                const std::string_view argId = colonPos == std::string_view::npos ? inside : inside.substr( 0u, colonPos );
                const std::string_view spec  = colonPos == std::string_view::npos ? std::string_view{} : inside.substr( colonPos + 1u );

                I32 explicitIndex = -1;
                if ( argId.empty() )
                {
                    sawAutoIndex = true;
                }
                else
                {
                    I32 parsed = 0;
                    for ( const char ch : argId )
                    {
                        if ( ch < '0' || ch > '9' )
                        {
                            return false;
                        }
                        parsed = parsed * 10 + ( ch - '0' );
                        if ( parsed > 64 )
                        {
                            return false;
                        }
                    }
                    explicitIndex = parsed;
                    sawManualIndex = true;
                }

                if ( sawAutoIndex && sawManualIndex )
                {
                    return false;
                }

                FmtPlaceholderKind kind = FmtPlaceholderKind::ANY;
                if ( !ParseFmtFormatSpec( spec, kind ) )
                {
                    return false;
                }

                out._fmt.push_back( FmtPlaceholder{ ._explicitIndex = explicitIndex, ._kind = kind } );
                i = closePos + 1u;
            }
            else if ( text[i] == '}' )
            {
                if ( i + 1u < text.size() && text[i + 1u] == '}' )
                {
                    i += 2u;
                    continue;
                }
                return false;
            }
            else
            {
                ++i;
            }
        }

        // 2. Validate and extract printf % placeholders (including escaped %%)
        enum class LengthMod : U8
        {
            NONE = 0u,
            HH,
            H,
            L,
            LL,
            J,
            Z,
            T,
            CAP_L
        };

        for ( size_t i = 0u; i < text.size(); )
        {
            if ( text[i] != '%' )
            {
                ++i;
                continue;
            }
            if ( i + 1u < text.size() && text[i + 1u] == '%' )
            {
                i += 2u;
                continue;
            }

            size_t p = i + 1u;
            while ( p < text.size() && ( text[p] == '-' || text[p] == '+' || text[p] == ' ' || text[p] == '#' || text[p] == '0' ) )
            {
                ++p;
            }

            bool starWidth = false;
            if ( p < text.size() && text[p] == '*' )
            {
                starWidth = true;
                ++p;
            }
            else
            {
                while ( p < text.size() && text[p] >= '0' && text[p] <= '9' )
                {
                    ++p;
                }
            }

            bool starPrecision = false;
            if ( p < text.size() && text[p] == '.' )
            {
                ++p;
                if ( p < text.size() && text[p] == '*' )
                {
                    starPrecision = true;
                    ++p;
                }
                else
                {
                    while ( p < text.size() && text[p] >= '0' && text[p] <= '9' )
                    {
                        ++p;
                    }
                }
            }

            LengthMod length = LengthMod::NONE;
            if ( p < text.size() )
            {
                if ( text[p] == 'h' )
                {
                    if ( p + 1u < text.size() && text[p + 1u] == 'h' )
                    {
                        length = LengthMod::HH;
                        p += 2u;
                    }
                    else
                    {
                        length = LengthMod::H;
                        ++p;
                    }
                }
                else if ( text[p] == 'l' )
                {
                    if ( p + 1u < text.size() && text[p + 1u] == 'l' )
                    {
                        length = LengthMod::LL;
                        p += 2u;
                    }
                    else
                    {
                        length = LengthMod::L;
                        ++p;
                    }
                }
                else if ( text[p] == 'j' ) { length = LengthMod::J; ++p; }
                else if ( text[p] == 'z' ) { length = LengthMod::Z; ++p; }
                else if ( text[p] == 't' ) { length = LengthMod::T; ++p; }
                else if ( text[p] == 'L' ) { length = LengthMod::CAP_L; ++p; }
            }

            if ( p >= text.size() )
            {
                out._hasMalformedPercent = true;
                ++i;
                continue;
            }

            const char spec = text[p];
            if ( spec == 'n' )
            {
                return false;
            }

            std::optional<PrintfPlaceholderKind> kind{};
            switch ( spec )
            {
                case 'd':
                case 'i':
                    if ( length == LengthMod::LL || length == LengthMod::J ) { kind = PrintfPlaceholderKind::SIGNED_LLONG; }
                    else if ( length == LengthMod::Z || length == LengthMod::T ) { kind = PrintfPlaceholderKind::SIGNED_SIZE; }
                    else if ( length == LengthMod::L ) { kind = PrintfPlaceholderKind::SIGNED_LONG; }
                    else { kind = PrintfPlaceholderKind::SIGNED_INT; }
                    break;
                case 'u':
                case 'o':
                case 'x':
                case 'X':
                    if ( length == LengthMod::LL || length == LengthMod::J ) { kind = PrintfPlaceholderKind::UNSIGNED_LLONG; }
                    else if ( length == LengthMod::Z || length == LengthMod::T ) { kind = PrintfPlaceholderKind::UNSIGNED_SIZE; }
                    else if ( length == LengthMod::L ) { kind = PrintfPlaceholderKind::UNSIGNED_LONG; }
                    else { kind = PrintfPlaceholderKind::UNSIGNED_INT; }
                    break;
                case 'f':
                case 'F':
                case 'e':
                case 'E':
                case 'g':
                case 'G':
                case 'a':
                case 'A':
                    kind = length == LengthMod::CAP_L ? PrintfPlaceholderKind::LONG_DOUBLE : PrintfPlaceholderKind::DOUBLE;
                    break;
                case 'c': kind = PrintfPlaceholderKind::CHAR; break;
                case 's': kind = length == LengthMod::L ? PrintfPlaceholderKind::WSTRING : PrintfPlaceholderKind::STRING; break;
                case 'p': kind = PrintfPlaceholderKind::POINTER; break;
                default: break;
            }

            if ( !kind.has_value() )
            {
                out._hasMalformedPercent = true;
                ++i;
                continue;
            }

            if ( starWidth )
            {
                out._printf.push_back( PrintfPlaceholderKind::SIGNED_INT );
            }
            if ( starPrecision )
            {
                out._printf.push_back( PrintfPlaceholderKind::SIGNED_INT );
            }
            out._printf.push_back( *kind );
            i = p + 1u;
        }

        return true;
    }

    [[nodiscard]] bool SignaturesMatch( const FormatSignature& expected, const FormatSignature& candidate ) noexcept
    {
        if ( expected._fmt != candidate._fmt || expected._printf != candidate._printf )
        {
            return false;
        }
        if ( !expected._printf.empty() && candidate._hasMalformedPercent )
        {
            return false;
        }
        return true;
    }

    [[nodiscard]] bool LoadIniIntoTable( const ResourcePath& file,
                                         hashMap<U64, LanguageEntry>& tableInOut,
                                         hashMap<U64, FormatSignature>& signaturesInOut,
                                         const bool isOverrideLayer )
    {
        std::string rawData;
        if ( readFile( file, FileType::BINARY, rawData ) != FileError::NONE )
        {
            return false;
        }

        const string filePathStr = file.string();
        if ( !ValidateRawIniStructure( rawData ) )
        {
            const U64 issueHash = _ID( Util::StringFormat( "ini_invalid:{}", filePathStr ) );
            if ( RecordIssueOnce( issueHash ) )
            {
                Console::warnfn( "[ Locale ] Ignoring incomplete or malformed localisation file [ {} ].", filePathStr );
            }
            return false;
        }

        // Use SimpleIni library for cross-platform INI parsing
        CSimpleIni languageFile( true, false, true );
        if ( languageFile.LoadData( rawData.data(), rawData.size() ) != SI_OK )
        {
            const U64 issueHash = _ID( Util::StringFormat( "ini_parse:{}", filePathStr ) );
            if ( RecordIssueOnce( issueHash ) )
            {
                Console::warnfn( "[ Locale ] Failed to parse localisation file [ {} ].", filePathStr );
            }
            return false;
        }

        CSimpleIni::TNamesDepend sections{};
        languageFile.GetAllSections( sections );

        for ( const auto& section : sections )
        {
            const CSimpleIni::TKeyVal* keyValue = languageFile.GetSection( section.pItem );
            if ( keyValue == nullptr )
            {
                continue;
            }

            for ( auto keyValuePairIt = keyValue->begin(); keyValuePairIt != keyValue->end(); ++keyValuePairIt )
            {
                const std::string_view keyName{ keyValuePairIt->first.pItem };
                const std::string_view value{ keyValuePairIt->second };
                const U64 keyHash = _ID( keyValuePairIt->first.pItem );

                FormatSignature candidateSig{};
                if ( !ExtractFormatSignature( value, candidateSig ) )
                {
                    const U64 issueHash = _ID( Util::StringFormat( "fmt_syntax:{}:{}", filePathStr, keyName ) );
                    if ( RecordIssueOnce( issueHash ) )
                    {
                        Console::warnfn( "[ Locale ] Ignoring key [ {} ] in [ {} ]: invalid format placeholder syntax.", keyName, filePathStr );
                    }
                    continue;
                }

                const auto existingSigIt = signaturesInOut.find( keyHash );
                if ( isOverrideLayer && existingSigIt != std::cend( signaturesInOut ) )
                {
                    if ( !SignaturesMatch( existingSigIt->second, candidateSig ) )
                    {
                        const U64 issueHash = _ID( Util::StringFormat( "fmt_mismatch:{}:{}", filePathStr, keyName ) );
                        if ( RecordIssueOnce( issueHash ) )
                        {
                            Console::warnfn( "[ Locale ] Ignoring key [ {} ] in [ {} ]: format placeholders do not match base entry.", keyName, filePathStr );
                        }
                        continue;
                    }
                }
                else
                {
                    signaturesInOut[keyHash] = MOV( candidateSig );
                }

                tableInOut[keyHash] = LanguageEntry
                {
                    ._value = keyValuePairIt->second,
                    ._sectionAndValue = Util::StringFormat( "[ {} ] {}", section.pItem, keyValuePairIt->second )
                };
            }
        }

        return true;
    }

    /// Callback for external file changes.
    static UpdateListener g_fileWatcherListener( []( [[maybe_unused]] const std::string_view dir, const std::string_view languageFile, const FileUpdateEvent evt )
    {
        if ( !g_init.load( std::memory_order_acquire ) )
        {
            return;
        }

        const Str<64> activeLanguage = CurrentLanguage();
        if ( activeLanguage.empty() )
        {
            return;
        }

        const bool isActiveLanguageFile = ( activeLanguage + g_languageFileExtension ).c_str() == languageFile;
        const bool isDefaultLanguageFile = ( Str<64>{ DEFAULT_LANG } + g_languageFileExtension ).c_str() == languageFile;
        if ( !isActiveLanguageFile && !isDefaultLanguageFile )
        {
            return;
        }

        if ( evt == FileUpdateEvent::DELETED && ProjectOverridePath().empty() )
        {
            return;
        }

        DIVIDE_UNUSED( ChangeLanguage( activeLanguage.c_str() ) );
    } );

    void UpdateProjectWatch( const ResourcePath& projectLocalisationPath )
    {
        if ( !g_fileWatcher || g_LanguageFileWatcher == nullptr )
        {
            return;
        }

        if ( g_projectWatchID.has_value() )
        {
            g_LanguageFileWatcher->removeWatch( *g_projectWatchID );
            g_projectWatchID.reset();
        }

        if ( !projectLocalisationPath.empty() && pathExists( projectLocalisationPath ) )
        {
            try
            {
                g_projectWatchID = g_LanguageFileWatcher->addWatch( FW::String( projectLocalisationPath.string() ), &g_fileWatcherListener );
            }
            catch ( const std::exception& )
            {
                g_projectWatchID.reset();
            }
        }
    }

    constexpr U32 g_fileWatcherUpdateFrameInterval = 120u;

} //detail

void LanguageData::setChangeLanguageCallback( const DELEGATE<void, std::string_view /*new language*/>& cbk )
{
    LockGuard<SharedMutex> w_lock( _languageTableMutex );
    _languageChangeCallback = cbk;
}

ResourcePath LanguageData::projectOverridePath() const
{
    SharedLock<SharedMutex> r_lock( _languageTableMutex );
    return _projectOverridePath;
}

Str<64> LanguageData::currentLanguage() const
{
    SharedLock<SharedMutex> r_lock( _languageTableMutex );
    return _currentLanguage;
}

void LanguageData::clearProjectOverridePathWithoutReload()
{
    LockGuard<SharedMutex> w_lock( _languageTableMutex );
    _projectOverridePath = detail::g_emptyPath;
}

ErrorCode LanguageData::setProjectOverridePath( const ResourcePath& projectLocalisationPath )
{
    Str<64> activeLanguage{};
    {
        LockGuard<SharedMutex> w_lock( _languageTableMutex );
        if ( _currentLanguage.empty() )
        {
            _projectOverridePath = projectLocalisationPath;
            return ErrorCode::NO_ERR;
        }
        activeLanguage = _currentLanguage;
    }

    return loadLanguage( activeLanguage.c_str(), projectLocalisationPath, true );
}

ErrorCode LanguageData::changeLanguage( const std::string_view newLanguage )
{
    const ResourcePath overridePath = projectOverridePath();
    return loadLanguage( newLanguage, overridePath, false );
}

ErrorCode LanguageData::loadLanguage( const std::string_view newLanguage, const ResourcePath& overridePath, const bool commitOverridePath )
{
    const Str<64> requestedLanguage{ newLanguage.data(), newLanguage.size() };
    if ( requestedLanguage.empty() )
    {
        return ErrorCode::NO_LANGUAGE_INI;
    }

    const ResourcePath baseFile = Paths::g_localisationPath / ( requestedLanguage + g_languageFileExtension );
    if ( !fileExists( baseFile ) )
    {
        return ErrorCode::NO_LANGUAGE_INI;
    }

    hashMap<U64, LanguageEntry> newTable{};
    hashMap<U64, detail::FormatSignature> signatures{};

    // Layer default language beneath non-default languages so untranslated keys fall back cleanly
    // and override entries are validated against the engine's enGB placeholders.
    const bool isDefaultLanguage = requestedLanguage == DEFAULT_LANG;
    bool hasDefaultBase = false;
    if ( !isDefaultLanguage )
    {
        const ResourcePath defaultBaseFile = Paths::g_localisationPath / ( Str<64>{ DEFAULT_LANG } + g_languageFileExtension );
        if ( fileExists( defaultBaseFile ) )
        {
            hasDefaultBase = detail::LoadIniIntoTable( defaultBaseFile, newTable, signatures, false );
        }
    }

    if ( !detail::LoadIniIntoTable( baseFile, newTable, signatures, !isDefaultLanguage && hasDefaultBase ) )
    {
        return ErrorCode::NO_LANGUAGE_INI;
    }

    // Layer optional per-project localisation overrides on top of engine strings.
    if ( !overridePath.empty() )
    {
        if ( !isDefaultLanguage )
        {
            const ResourcePath defaultProjectFile = overridePath / ( Str<64>{ DEFAULT_LANG } + g_languageFileExtension );
            if ( fileExists( defaultProjectFile ) )
            {
                DIVIDE_UNUSED( detail::LoadIniIntoTable( defaultProjectFile, newTable, signatures, true ) );
            }
        }

        const ResourcePath projectFile = overridePath / ( requestedLanguage + g_languageFileExtension );
        if ( fileExists( projectFile ) )
        {
            DIVIDE_UNUSED( detail::LoadIniIntoTable( projectFile, newTable, signatures, true ) );
        }
    }

    LangCallback callbackCopy{};
    {
        LockGuard<SharedMutex> w_lock( _languageTableMutex );
        if ( !_languageTable.empty() )
        {
            // Keep retired tables alive until Locale::Clear() so raw const char* pointers
            // already returned by Locale::Get remain valid across reloads and project switches.
            _retiredTables.emplace_back( MOV( _languageTable ) );
        }
        _languageTable = MOV( newTable );
        _currentLanguage = requestedLanguage;
        if ( commitOverridePath )
        {
            _projectOverridePath = overridePath;
        }
        callbackCopy = _languageChangeCallback;
    }

    if ( callbackCopy )
    {
        callbackCopy( requestedLanguage.c_str() );
    }

    return ErrorCode::NO_ERR;
}

const char* LanguageData::get( const U64 key, const std::string_view keyName, const bool appendSection, const char* defaultValue ) const
{
    // When we ask for a string for the given key, we check our language cache first
    SharedLock<SharedMutex> r_lock( _languageTableMutex );
    const auto entry = _languageTable.find( key );
    if ( entry != std::cend( _languageTable ) )
    {
        return appendSection ? entry->second._sectionAndValue.c_str() : entry->second._value.c_str();
    }

    if ( defaultValue != nullptr )
    {
        return defaultValue;
    }

    bool shouldLog = false;
    {
        LockGuard<Mutex> logLock( _loggedMissingKeysMutex );
        shouldLog = _loggedMissingKeys.insert( key ).second;
    }
    if ( shouldLog )
    {
        if ( !keyName.empty() )
        {
            Console::warnfn( "[ Locale ] Missing localisation key [ {} ].", keyName );
        }
        else
        {
            Console::warnfn( "[ Locale ] Missing localisation key hash [ {} ].", key );
        }
    }

    return MISSING_KEY_PLACEHOLDER;
}

bool LanguageData::tryGet( const U64 key, string& valueOut, const bool appendSection ) const
{
    SharedLock<SharedMutex> r_lock( _languageTableMutex );
    const auto entry = _languageTable.find( key );
    if ( entry == std::cend( _languageTable ) )
    {
        return false;
    }

    valueOut = appendSection ? entry->second._sectionAndValue : entry->second._value;
    return true;
}

ErrorCode Init( const char* newLanguage )
{
    Clear();

    if constexpr ( !Config::Build::IS_SHIPPING_BUILD && Config::ENABLE_LOCALE_FILE_WATCHER )
    {
        static bool s_ignoredConfigured = false;
        if ( !s_ignoredConfigured )
        {
            detail::g_fileWatcherListener.addIgnoredEndCharacter( '~' );
            detail::g_fileWatcherListener.addIgnoredExtension( "tmp" );
            s_ignoredConfigured = true;
        }

        if ( pathExists( Paths::g_localisationPath ) )
        {
            try
            {
                detail::g_LanguageFileWatcher = std::make_unique<FW::FileWatcher>();
                detail::g_LanguageFileWatcher->addWatch( FW::String( Paths::g_localisationPath.string() ), &detail::g_fileWatcherListener );
                detail::g_fileWatcher = true;
            }
            catch ( const std::exception& )
            {
                detail::g_LanguageFileWatcher.reset();
                detail::g_fileWatcher = false;
            }
        }
    }
    else
    {
        detail::g_fileWatcher = false;
    }

    LanguageData_uptr data = std::make_unique<LanguageData>();
    const ErrorCode err = data->changeLanguage( newLanguage );
    if ( err != ErrorCode::NO_ERR )
    {
        Clear();
        return err;
    }

    {
        LockGuard<SharedMutex> stateLock( detail::g_stateMutex );
        detail::g_projectWatchID.reset();
        detail::g_data = MOV( data );
        detail::g_init.store( true, std::memory_order_release );
    }
    return ErrorCode::NO_ERR;
}

bool IsInitialized() noexcept
{
    return detail::g_init.load( std::memory_order_acquire );
}

void Clear() noexcept
{
    {
        LockGuard<SharedMutex> stateLock( detail::g_stateMutex );
        detail::g_init.store( false, std::memory_order_release );
        detail::g_projectWatchID.reset();
        detail::g_data.reset();
    }

    detail::ClearLoggedIssues();
    detail::g_LanguageFileWatcher.reset();
    detail::g_fileWatcher = false;
}

void Idle()
{
    static U32 updateCounter = detail::g_fileWatcherUpdateFrameInterval;
    if ( detail::g_fileWatcher && --updateCounter == 0u )
    {
        detail::g_LanguageFileWatcher->update();
        updateCounter = detail::g_fileWatcherUpdateFrameInterval;
    }
}

ErrorCode ChangeLanguage( const char* newLanguage )
{
    SharedLock<SharedMutex> stateLock( detail::g_stateMutex );
    if ( detail::g_data == nullptr || newLanguage == nullptr )
    {
        return ErrorCode::NO_LANGUAGE_INI;
    }

    return detail::g_data->changeLanguage( newLanguage );
}

ErrorCode SetProjectOverridePath( const ResourcePath& projectLocalisationPath )
{
    SharedLock<SharedMutex> stateLock( detail::g_stateMutex );
    if ( detail::g_data == nullptr )
    {
        return ErrorCode::NO_LANGUAGE_INI;
    }

    const ErrorCode err = detail::g_data->setProjectOverridePath( projectLocalisationPath );
    if ( err == ErrorCode::NO_ERR )
    {
        detail::UpdateProjectWatch( projectLocalisationPath );
    }
    return err;
}

void ClearProjectOverridePath( const bool reload )
{
    SharedLock<SharedMutex> stateLock( detail::g_stateMutex );
    if ( detail::g_data == nullptr )
    {
        return;
    }

    if ( !reload )
    {
        detail::g_data->clearProjectOverridePathWithoutReload();
        detail::UpdateProjectWatch( detail::g_emptyPath );
        return;
    }

    if ( detail::g_data->setProjectOverridePath( detail::g_emptyPath ) == ErrorCode::NO_ERR )
    {
        detail::UpdateProjectWatch( detail::g_emptyPath );
    }
}

ResourcePath ProjectOverridePath()
{
    SharedLock<SharedMutex> stateLock( detail::g_stateMutex );
    return detail::g_data != nullptr ? detail::g_data->projectOverridePath() : detail::g_emptyPath;
}

const char* Get( const U64 key, const bool appendSection, const char* defaultValue )
{
    return GetNamed( key, {}, appendSection, defaultValue );
}

const char* GetNamed( const U64 key, const std::string_view keyName, const bool appendSection, const char* defaultValue )
{
    SharedLock<SharedMutex> stateLock( detail::g_stateMutex );
    if ( detail::g_data == nullptr )
    {
        if ( defaultValue != nullptr )
        {
            return defaultValue;
        }

        const U64 issueHash = key ^ 0x9E3779B97F4A7C15ull;
        if ( detail::RecordIssueOnce( issueHash ) )
        {
            if ( !keyName.empty() )
            {
                Console::warnfn( "[ Locale ] Requested localisation key [ {} ] while Locale is not initialized.", keyName );
            }
            else
            {
                Console::warnfn( "[ Locale ] Requested localisation key hash [ {} ] while Locale is not initialized.", key );
            }
        }
        return MISSING_KEY_PLACEHOLDER;
    }

    return detail::g_data->get( key, keyName, appendSection, defaultValue );
}

bool TryGet( const U64 key, string& valueOut, const bool appendSection )
{
    SharedLock<SharedMutex> stateLock( detail::g_stateMutex );
    if ( detail::g_data == nullptr )
    {
        return false;
    }

    return detail::g_data->tryGet( key, valueOut, appendSection );
}

bool TryGet( const std::string_view key, string& valueOut, const bool appendSection )
{
    if ( key.empty() || key.size() > MAX_KEY_LENGTH )
    {
        return false;
    }

    return TryGet( _ID( key ), valueOut, appendSection );
}

void SetChangeLanguageCallback( const DELEGATE<void, std::string_view /*new language*/>& cbk )
{
    SharedLock<SharedMutex> stateLock( detail::g_stateMutex );
    if ( detail::g_data == nullptr )
    {
        return;
    }

    detail::g_data->setChangeLanguageCallback( cbk );
}

Str<64> CurrentLanguage()
{
    SharedLock<SharedMutex> stateLock( detail::g_stateMutex );
    return detail::g_data != nullptr ? detail::g_data->currentLanguage() : Str<64>{};
}

}  // namespace Divide::Locale
