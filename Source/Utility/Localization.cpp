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

    static LanguageData_uptr g_data = nullptr;

    /// External modification monitoring system
    static std::unique_ptr<FW::FileWatcher> g_LanguageFileWatcher = nullptr;
    static std::optional<FW::WatchID> g_projectWatchID = std::nullopt;

    [[nodiscard]] bool LoadIniIntoTable( const ResourcePath& file, hashMap<U64, LanguageEntry>& tableInOut )
    {
        std::string rawData;
        if ( readFile( file, FileType::BINARY, rawData ) != FileError::NONE )
        {
            return false;
        }

        // Use SimpleIni library for cross-platform INI parsing
        CSimpleIni languageFile( true, false, true );
        if ( languageFile.LoadData( rawData.data(), rawData.size() ) != SI_OK )
        {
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
                tableInOut[_ID( keyValuePairIt->first.pItem )] = LanguageEntry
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
        if ( !g_init.load( std::memory_order_acquire ) || g_data == nullptr )
        {
            return;
        }

        const Str<64> activeLanguage = g_data->currentLanguage();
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

        if ( evt == FileUpdateEvent::DELETED && g_data->projectOverridePath().empty() )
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
    DIVIDE_ASSERT( !requestedLanguage.empty() );

    const ResourcePath baseFile = Paths::g_localisationPath / ( requestedLanguage + g_languageFileExtension );
    if ( !fileExists( baseFile ) )
    {
        return ErrorCode::NO_LANGUAGE_INI;
    }

    hashMap<U64, LanguageEntry> newTable{};

    // Layer default language beneath non-default languages so untranslated keys fall back cleanly.
    const bool isDefaultLanguage = requestedLanguage == DEFAULT_LANG;
    if ( !isDefaultLanguage )
    {
        const ResourcePath defaultBaseFile = Paths::g_localisationPath / ( Str<64>{ DEFAULT_LANG } + g_languageFileExtension );
        if ( fileExists( defaultBaseFile ) )
        {
            DIVIDE_UNUSED( detail::LoadIniIntoTable( defaultBaseFile, newTable ) );
        }
    }

    if ( !detail::LoadIniIntoTable( baseFile, newTable ) )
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
                DIVIDE_UNUSED( detail::LoadIniIntoTable( defaultProjectFile, newTable ) );
            }
        }

        const ResourcePath projectFile = overridePath / ( requestedLanguage + g_languageFileExtension );
        if ( fileExists( projectFile ) )
        {
            DIVIDE_UNUSED( detail::LoadIniIntoTable( projectFile, newTable ) );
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

const char* LanguageData::get( const U64 key, const bool appendSection, const char* defaultValue ) const
{
    // When we ask for a string for the given key, we check our language cache first
    SharedLock<SharedMutex> r_lock( _languageTableMutex );
    const auto& entry = _languageTable.find( key );
    if ( entry != std::cend( _languageTable ) )
    {
        // Usually, the entire language table is loaded.
        return appendSection ? entry->second._sectionAndValue.c_str() : entry->second._value.c_str();
    }

    if ( defaultValue != nullptr )
    {
        return defaultValue;
    }

    DIVIDE_ASSERT( false, "Locale error: INVALID STRING KEY!" );

    return "MISSING_ENTRY_NO_DEFAULT";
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

    detail::g_projectWatchID.reset();
    detail::g_data = std::make_unique<LanguageData>();
    const ErrorCode err = detail::g_data->changeLanguage( newLanguage );
    if ( err != ErrorCode::NO_ERR )
    {
        Clear();
        return err;
    }

    detail::g_init.store( true, std::memory_order_release );
    return ErrorCode::NO_ERR;
}

bool IsInitialized() noexcept
{
    return detail::g_init.load( std::memory_order_acquire ) && detail::g_data != nullptr;
}

void Clear() noexcept
{
    detail::g_init.store( false, std::memory_order_release );
    detail::g_projectWatchID.reset();
    detail::g_data.reset();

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
    DIVIDE_ASSERT( detail::g_data != nullptr );

    return detail::g_data->changeLanguage( newLanguage );
}

ErrorCode SetProjectOverridePath( const ResourcePath& projectLocalisationPath )
{
    DIVIDE_ASSERT( detail::g_data != nullptr );

    const ErrorCode err = detail::g_data->setProjectOverridePath( projectLocalisationPath );
    if ( err == ErrorCode::NO_ERR )
    {
        detail::UpdateProjectWatch( projectLocalisationPath );
    }
    return err;
}

void ClearProjectOverridePath()
{
    if ( !IsInitialized() )
    {
        return;
    }

    if ( detail::g_data->setProjectOverridePath( detail::g_emptyPath ) == ErrorCode::NO_ERR )
    {
        detail::UpdateProjectWatch( detail::g_emptyPath );
    }
}

ResourcePath ProjectOverridePath()
{
    return IsInitialized() ? detail::g_data->projectOverridePath() : detail::g_emptyPath;
}

const char* Get( const U64 key, const bool appendSection, const char* defaultValue )
{
    DIVIDE_ASSERT( detail::g_data != nullptr );

    return detail::g_data->get( key, appendSection, defaultValue );
}

bool TryGet( const U64 key, string& valueOut, const bool appendSection )
{
    if ( !IsInitialized() )
    {
        return false;
    }

    return detail::g_data->tryGet( key, valueOut, appendSection );
}

bool TryGet( const std::string_view key, string& valueOut, const bool appendSection )
{
    if ( !IsInitialized() || key.empty() )
    {
        return false;
    }

    return detail::g_data->tryGet( _ID( key ), valueOut, appendSection );
}

void SetChangeLanguageCallback( const DELEGATE<void, std::string_view /*new language*/>& cbk )
{
    DIVIDE_ASSERT( detail::g_data != nullptr );

    detail::g_data->setChangeLanguageCallback( cbk );
}

Str<64> CurrentLanguage()
{
    return IsInitialized() ? detail::g_data->currentLanguage() : Str<64>{};
}

}  // namespace Divide::Locale
