// Copyright (c) 2026 DIVIDE-Studio
// Copyright (c) 2009-2026 Ionut Cava

#pragma once
#ifndef DVD_EDITOR_APPEARANCE_H_
#define DVD_EDITOR_APPEARANCE_H_

#include "Platform/Headers/PlatformDataTypes.h"

#include <SDL3/SDL_video.h>
#include <imgui.h>
#include <optional>

namespace Divide
{
    struct ResourcePath;

    namespace XML
    {
        class Node;
    }

    namespace EditorFonts
    {
        constexpr const char* REGULAR = "Roboto-Medium.ttf";
        constexpr const char* BOLD    = "OpenSans-Bold.ttf";
        constexpr F32 TEXT_SIZE       = 13.f;
        constexpr F32 HEADING_SIZE    = 16.f;
        constexpr F32 ICON_SIZE       = 16.f;
    }

    namespace EditorTheme
    {
        constexpr I32 DIVIDE_LIGHT = 0;
        constexpr I32 DIVIDE_DARK  = 1;
        constexpr I32 SYSTEM       = 2;
        constexpr I32 COUNT        = 3;
        constexpr std::array<const char*, COUNT> NAMES{ "Light", "Dark", "System" };
        // The personal settings file both programs read the theme from.
        constexpr const char* SETTINGS_FILE_NAME = "Editor.xml";

        enum class TitleState : U8
        {
            PLAYING,
            PAUSED,
            STOPPED
        };

        void DrawTitleGradient( ImVec2 topLeft, ImVec2 bottomRight, TitleState state );
        [[nodiscard]] F32 SelectorWidth();
        [[nodiscard]] I32 DrawSelector( ImVec2 position, I32 selection );
        [[nodiscard]] bool SavePreference( const ResourcePath& directory, I32 theme, std::string& errorOut );
        /// The theme a personal settings file selects. Settings equal to the shared defaults are left out of that
        /// file, so a missing entry means the shared theme. Empty when that file is missing or holds no
        /// readable editor settings.
        [[nodiscard]] std::optional<I32> SavedPreference( const ResourcePath& file, const XML::Node& sharedEditor );

        [[nodiscard]] constexpr I32 FromName( const std::string_view name ) noexcept
        {
            for ( I32 index = 0; index < COUNT; ++index )
            {
                if ( name == NAMES[index] )
                {
                    return index;
                }
            }
            return SYSTEM;
        }

        /// The editor writes its own theme only after the user changed it there. Otherwise it keeps the saved
        /// one, which a launcher may have changed while the editor was open.
        [[nodiscard]] constexpr I32 ThemeToSave( const I32 current, const bool editedHere, const std::optional<I32> saved ) noexcept
        {
            return editedHere || !saved.has_value() ? current : *saved;
        }

        [[nodiscard]] constexpr I32 Resolve( const I32 selection, const SDL_SystemTheme systemTheme ) noexcept
        {
            if ( selection != DIVIDE_LIGHT && selection != DIVIDE_DARK )
            {
                return systemTheme == SDL_SYSTEM_THEME_LIGHT ? DIVIDE_LIGHT : DIVIDE_DARK;
            }
            return selection;
        }
    }

    namespace EditorUIScale
    {
        constexpr I32 MIN_PERCENT     = 75;
        constexpr I32 MAX_PERCENT     = 200;
        constexpr I32 DEFAULT_PERCENT = 100;
        constexpr std::array<I32, 9> PRESETS = { 75, 85, 90, 100, 110, 125, 150, 175, 200 };
        constexpr std::array<const char*, PRESETS.size()> PRESET_LABELS =
        {
            "75%", "85%", "90%", "100%", "110%", "125%", "150%", "175%", "200%"
        };
        static_assert( PRESETS.front() == MIN_PERCENT && PRESETS.back() == MAX_PERCENT );

        [[nodiscard]] constexpr I32 ClampPercent( const I32 percent ) noexcept
        {
            return std::clamp( percent, MIN_PERCENT, MAX_PERCENT );
        }

        /// The scale applied to fonts and style sizes: monitor content scale times the user's percentage.
        /// Both factors are always applied to the unscaled theme, so repeated changes never compound.
        [[nodiscard]] inline F32 EffectiveScale( const F32 monitorScale, const I32 percent ) noexcept
        {
            const F32 monitor = ( std::isfinite( monitorScale ) && monitorScale > 0.f ) ? monitorScale : 1.f;
            return monitor * ( to_F32( ClampPercent( percent ) ) / 100.f );
        }
    }

    namespace Util
    {
        // Semantic colours shared by editor widgets that show simulation state or destructive actions.
        namespace ThemeColours
        {
            struct Palette
            {
                ImVec4 _accent;
                ImVec4 _playing;
                ImVec4 _paused;
                ImVec4 _danger;
            };

            [[nodiscard]] const Palette& Current() noexcept;
        }

        // themeIndex is a resolved style index.
        void ApplyEditorTheme( I32 themeIndex );

        // Dialog buttons share two colours: red declines (Cancel, No), green accepts (Yes, OK, Save, ...).
        bool CancelButton( const char* label, const ImVec2& size = ImVec2( 0.f, 0.f ) );
        bool ConfirmButton( const char* label, const ImVec2& size = ImVec2( 0.f, 0.f ) );
    }
}

#endif // DVD_EDITOR_APPEARANCE_H_
