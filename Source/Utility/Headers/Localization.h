/*
   Copyright (c) 2018 DIVIDE-Studio
   Copyright (c) 2009 Ionut Cava

   This file is part of DIVIDE Framework.

   Permission is hereby granted, free of charge, to any person obtaining a copy
   of this software
   and associated documentation files (the "Software"), to deal in the Software
   without restriction,
   including without limitation the rights to use, copy, modify, merge, publish,
   distribute, sublicense,
   and/or sell copies of the Software, and to permit persons to whom the
   Software is furnished to do so,
   subject to the following conditions:

   The above copyright notice and this permission notice shall be included in
   all copies or substantial portions of the Software.

   THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
   IMPLIED,
   INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY, FITNESS FOR A
   PARTICULAR PURPOSE AND NONINFRINGEMENT.
   IN NO EVENT SHALL THE AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM,
   DAMAGES OR OTHER LIABILITY,
   WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM, OUT OF OR
   IN CONNECTION WITH THE SOFTWARE
   OR THE USE OR OTHER DEALINGS IN THE SOFTWARE.

 */

#pragma once
#ifndef DVD_LOCALE_H_
#define DVD_LOCALE_H_

#include "Platform/File/Headers/ResourcePath.h"

namespace Divide {

enum class ErrorCode : I8;
enum class FileUpdateEvent : U8;

namespace Locale {
constexpr const char* DEFAULT_LANG = "enGB";
constexpr const char* const g_languageFileExtension = ".ini";

struct LanguageEntry
{
    string _value;
    string _sectionAndValue;
};

class LanguageData {
public:
    using LangCallback = DELEGATE<void, std::string_view/*new language*/>;

    [[nodiscard]] ErrorCode changeLanguage( std::string_view newLanguage );
    [[nodiscard]] ErrorCode setProjectOverridePath( const ResourcePath& projectLocalisationPath );
    [[nodiscard]] ResourcePath projectOverridePath() const;
    [[nodiscard]] Str<64> currentLanguage() const;

    [[nodiscard]] const char* get( U64 key, bool appendSection, const char* defaultValue ) const;
    [[nodiscard]] bool tryGet( U64 key, string& valueOut, bool appendSection ) const;
    void setChangeLanguageCallback( const DELEGATE<void, std::string_view /*new language*/>& cbk );

private:
    [[nodiscard]] ErrorCode loadLanguage( std::string_view newLanguage, const ResourcePath& overridePath, bool commitOverridePath );

    /// Each string key in the map matches a key in the language ini file
    /// each string value in the map matches the value in the ini file for the given key
    /// Basically, the hashMap is a direct copy of the [language] section of the give ini file
    hashMap<U64, LanguageEntry> _languageTable{};
    /// Previous tables kept alive until Locale::Clear() so raw const char* returned by Locale::Get
    /// never dangles across language reloads, project switches or concurrent worker-thread logging.
    vector<hashMap<U64, LanguageEntry>> _retiredTables{};
    mutable SharedMutex _languageTableMutex{};
    LangCallback _languageChangeCallback{};
    ResourcePath _projectOverridePath{};
    Str<64> _currentLanguage{};
};

FWD_DECLARE_MANAGED_CLASS(LanguageData);

/// Reset everything and load the specified language file.
[[nodiscard]] ErrorCode Init( const char* newLanguage = DEFAULT_LANG );
[[nodiscard]] bool IsInitialized() noexcept;
void Clear() noexcept;
void Idle();
/// Although the language can be set at compile time, in-game options may support
/// language changes
[[nodiscard]] ErrorCode ChangeLanguage( const char* newLanguage );
/// Sets the per-project localisation folder (e.g. Projects/<Project>/Localisation) and reloads the active language.
/// Keys in the project file add game-specific entries or override engine keys without modifying engine files.
/// Passing an empty path clears any active project override.
[[nodiscard]] ErrorCode SetProjectOverridePath( const ResourcePath& projectLocalisationPath );
void ClearProjectOverridePath();
[[nodiscard]] ResourcePath ProjectOverridePath();
void SetChangeLanguageCallback( const DELEGATE<void, std::string_view /*new language*/>& cbk );
/// Query the current language code to detect changes
[[nodiscard]] Str<64> CurrentLanguage();
/// usage: Locale::Get("A_B_C")) or Locale::Get("A_B_C"), true/false, "X") where "A_B_C" is the language key we want
/// and "X" is a default string in case the key does not exist in the INI file
/// appendSection will add [ sectionName ] in front of the returned string.
[[nodiscard]] const char* Get( U64 key, bool appendSection = true, const char* defaultValue = nullptr );
/// Non-asserting lookup that copies the value out under the table lock. Safe for scripts and dynamic keys.
[[nodiscard]] bool TryGet( U64 key, string& valueOut, bool appendSection = false );
[[nodiscard]] bool TryGet( std::string_view key, string& valueOut, bool appendSection = false );

#ifndef LOCALE_STR
#define LOCALE_STR(X) ::Divide::Locale::Get( ::Divide::_ID( X ) )
#endif //LOCALE_STR

#ifndef LOCALE_TEXT
#define LOCALE_TEXT(X) ::Divide::Locale::Get( ::Divide::_ID( X ), false )
#endif //LOCALE_TEXT

}  // namespace Locale
}  // namespace Divide

#endif //DVD_LOCALE_H_
