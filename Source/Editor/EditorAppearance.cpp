// Copyright (c) 2026 DIVIDE-Studio
// Copyright (c) 2009-2026 Ionut Cava

#include "Headers/EditorAppearance.h"

#include "Platform/File/Headers/FileManagement.h"
#include "Utility/Headers/Localization.h"
#include "Utility/Headers/XMLNode.h"

#include <IconsForkAwesome.h>
#include <imgui_internal.h>

namespace Divide
{
    namespace EditorTheme
    {
        constexpr F32 BUTTON_WIDTH = 1.95f;
        constexpr F32 BUTTON_SPACING = 0.55f;

        [[nodiscard]] static bool IsLight() noexcept
        {
            const ImVec4 background = ImGui::GetStyleColorVec4( ImGuiCol_WindowBg );
            return background.x * 0.2126f + background.y * 0.7152f + background.z * 0.0722f >= 0.5f;
        }

        void DrawTitleGradient( const ImVec2 topLeft, const ImVec2 bottomRight, const TitleState state )
        {
            const bool light    = IsLight();
            const auto& palette = Util::ThemeColours::Current();
            ImVec4 colour       = palette._playing;
            if ( state == TitleState::PAUSED )
            {
                colour = light ? ImVec4( 1.f, 0.82f, 0.1f, 1.f ) : palette._paused;
            }
            else if ( state == TitleState::STOPPED )
            {
                colour = light ? ImVec4( 0.878f, 0.302f, 0.302f, 1.f ) : palette._danger;
            }

            colour.w          = light ? 1.f : 0.14f;
            const ImU32 start = ImGui::GetColorU32( colour );
            const ImU32 end   = start & ~IM_COL32_A_MASK;
            const F32 width   = std::max( ImGui::GetFontSize() * 30.f, ( bottomRight.x - topLeft.x ) * 0.45f );
            const ImVec2 fadeEnd( std::min( topLeft.x + width, bottomRight.x ), bottomRight.y );
            ImGui::GetWindowDrawList()->AddRectFilledMultiColor( topLeft,
                                                                 fadeEnd,
                                                                 start,
                                                                 end,
                                                                 end,
                                                                 start );
        }

        F32 SelectorWidth()
        {
            return ImGui::GetFontSize() * ( BUTTON_WIDTH * COUNT + BUTTON_SPACING * ( COUNT - 1 ) );
        }

        I32 DrawSelector( const ImVec2 position, const I32 selection )
        {
            const ImVec2 size( ImGui::GetFontSize() * BUTTON_WIDTH, ImGui::GetFrameHeight() );
            const F32 buttonSpacing = ImGui::GetFontSize() * BUTTON_SPACING;
            I32 requested = selection;
            struct ThemeButton
            {
                I32 _selection;
                const char* _icon;
                const char* _id;
                U64 _tooltipKey;
                const char* _fallbackTooltip;
            };
            constexpr ThemeButton buttons[] = {
                { EditorTheme::DIVIDE_LIGHT, ICON_FK_SUN_O, "##ThemeLight", _ID( "EDITOR_THEME_LIGHT" ), "Light" },
                { EditorTheme::DIVIDE_DARK, ICON_FK_MOON_O, "##ThemeDark", _ID( "EDITOR_THEME_DARK" ), "Dark" },
                { EditorTheme::SYSTEM, ICON_FK_DESKTOP, "##ThemeSystem", _ID( "EDITOR_THEME_FOLLOW_SYSTEM" ), "Follow system appearance" },
            };

            ImDrawList* drawList = ImGui::GetWindowDrawList();
            F32 buttonX = position.x;
            for ( const ThemeButton& theme : buttons )
            {
                const ImVec2 buttonPos( buttonX, position.y );
                ImGui::SetCursorScreenPos( buttonPos );
                const bool pressed = ImGui::InvisibleButton( theme._id, size, ImGuiButtonFlags_EnableNav );
                const ImGuiID buttonID = ImGui::GetItemID();
                const bool hovered = ImGui::IsItemHovered();
                const bool selected = selection == theme._selection;
                const ImGuiCol buttonColour = selected ? ImGuiCol_ButtonActive : ImGuiCol_ButtonHovered;
                if ( selected || hovered )
                {
                    drawList->AddRectFilled( buttonPos,
                                             ImVec2( buttonPos.x + size.x, buttonPos.y + size.y ),
                                             ImGui::GetColorU32( buttonColour ),
                                             ImGui::GetStyle().FrameRounding );
                }

                const ImVec2 iconSize = ImGui::CalcTextSize( theme._icon );
                const ImVec2 iconPos( buttonPos.x + (size.x - iconSize.x) * 0.5f,
                                      buttonPos.y + (size.y - iconSize.y) * 0.5f );
                drawList->AddText( iconPos, ImGui::GetColorU32( ImGuiCol_Text ), theme._icon );
                ImGui::RenderNavCursor( ImRect( buttonPos, ImVec2( buttonPos.x + size.x, buttonPos.y + size.y ) ),
                                        buttonID,
                                        ImGuiNavRenderCursorFlags_Compact );

                if ( pressed )
                {
                    requested = theme._selection;
                }
                const char* tooltip = Locale::IsInitialized() ? Locale::Get( theme._tooltipKey, false, theme._fallbackTooltip ) : theme._fallbackTooltip;
                ImGui::SetItemTooltip( "%s", tooltip );
                buttonX += size.x + buttonSpacing;
            }
            return requested;
        }

        bool SavePreference( const ResourcePath& directory, const I32 theme, std::string& errorOut )
        {
            errorOut.clear();
            if ( theme < 0 || theme >= COUNT )
            {
                errorOut = Locale::IsInitialized() ? LOCALE_TEXT( "EDITOR_ERROR_UNKNOWN_THEME" ) : "Unknown editor theme.";
                return false;
            }
            constexpr std::string_view FILE_NAME = SETTINGS_FILE_NAME;
            const ResourcePath file   = directory / FILE_NAME;
            const ResourcePath backup = directory / ( string{ SETTINGS_FILE_NAME } + ".bak" );
            XML::Document document;
            string error;
            const auto load = [&document, &error]( const ResourcePath& path )
            {
                return fileExists( path ) && document.load( path, XML::Whitespace::KEEP, &error ) &&
                       document.root().child( "editor" ).valid();
            };
            // Like the editor, fall back to the backup when the primary file is missing or unreadable.
            if ( !load( file ) && !load( backup ) )
            {
                if ( fileExists( file ) || fileExists( backup ) )
                {
                    errorOut = error.empty()
                        ? ( Locale::IsInitialized() ? LOCALE_TEXT( "EDITOR_ERROR_MISSING_SETTINGS_XML" ) : "Missing editor settings in XML." )
                        : error.c_str();
                    return false;
                }
                document.clear();
            }
            document.root().ensureChild( "editor" ).ensureChild( "theme" ).setText( NAMES[theme] );
            const string xml = document.toString( XML::Indent::FOUR_SPACES );
            const std::array parts{ std::as_bytes( std::span{ xml.data(), xml.size() } ) };
            const FileError result = writeFileReplacing( directory, FILE_NAME, parts );
            if ( result != FileError::NONE )
            {
                errorOut = Names::fileError[to_base( result )];
                return false;
            }
            return true;
        }

        std::optional<I32> SavedPreference( const ResourcePath& file, const XML::Node& sharedEditor )
        {
            XML::Document document;
            if ( !fileExists( file ) || !document.load( file, XML::Whitespace::TRIM ) )
            {
                return std::nullopt;
            }
            const XML::Node editor = document.root().child( "editor" );
            if ( !editor )
            {
                return std::nullopt;
            }
            const XML::Node saved = editor.child( "theme" );
            const XML::Node theme = saved ? saved : sharedEditor.child( "theme" );
            return theme ? std::optional<I32>{ FromName( theme.text() ) } : std::nullopt;
        }
    }

    namespace Util
    {
        namespace
        {
            constexpr ThemeColours::Palette DARK_THEME_COLOURS
            {
                { 0.298f, 0.553f, 0.965f, 1.f },
                { 0.247f, 0.749f, 0.416f, 1.f },
                { 0.878f, 0.639f, 0.227f, 1.f },
                { 0.878f, 0.302f, 0.302f, 1.f },
            };
            constexpr ThemeColours::Palette LIGHT_THEME_COLOURS
            {
                { 0.137f, 0.341f, 0.706f, 1.f },
                { 0.094f, 0.404f, 0.224f, 1.f },
                { 0.525f, 0.306f, 0.035f, 1.f },
                { 0.702f, 0.149f, 0.188f, 1.f },
            };
        }

        const ThemeColours::Palette& ThemeColours::Current() noexcept
        {
            return EditorTheme::IsLight() ? LIGHT_THEME_COLOURS : DARK_THEME_COLOURS;
        }

        static void ApplyUnscaledEditorTheme( I32 themeIndex );

        void ApplyEditorTheme( const I32 themeIndex )
        {
            ImGuiStyle& currentStyle = ImGui::GetStyle();
            const F32 dpiScale = currentStyle.FontScaleDpi;
            ApplyUnscaledEditorTheme( themeIndex );
            currentStyle.ScaleAllSizes( dpiScale );
            currentStyle.FontScaleDpi = dpiScale;
        }

        void ApplyUnscaledEditorTheme( const I32 themeIndex )
        {
            ImGuiStyle& style = ImGui::GetStyle();
            style = ImGuiStyle();
            const bool light = themeIndex == EditorTheme::DIVIDE_LIGHT;
            if ( light )
            {
                ImGui::StyleColorsLight( &style );
            }
            else
            {
                ImGui::StyleColorsDark( &style );
            }

            style.WindowPadding     = ImVec2( 8.f, 8.f );
            style.FramePadding      = ImVec2( 8.f, 4.f );
            style.ItemSpacing       = ImVec2( 8.f, 6.f );
            style.ItemInnerSpacing  = ImVec2( 6.f, 4.f );
            style.IndentSpacing     = 18.f;
            style.ScrollbarSize     = 12.f;
            style.GrabMinSize       = 10.f;
            style.WindowBorderSize  = 1.f;
            style.ChildBorderSize   = 1.f;
            style.PopupBorderSize   = 1.f;
            style.FrameBorderSize   = 1.f;
            style.TabBorderSize     = 0.f;
            style.WindowRounding    = 4.f;
            style.ChildRounding     = 4.f;
            style.FrameRounding     = 4.f;
            style.PopupRounding     = 4.f;
            style.ScrollbarRounding = 6.f;
            style.GrabRounding      = 4.f;
            style.TabRounding       = 4.f;
            style.DisabledAlpha     = 0.4f;

            const auto rgb = []( const U32 hex, const F32 alpha = 1.f )
            {
                return ImVec4( to_F32( (hex >> 16) & 0xFFu ) / 255.f, to_F32( (hex >> 8) & 0xFFu ) / 255.f, to_F32( hex & 0xFFu ) / 255.f, alpha );
            };

            ImVec4* colours = style.Colors;
            if ( light )
            {
                colours[ImGuiCol_Text]                         = rgb( 0x172536 );
                colours[ImGuiCol_TextDisabled]                 = rgb( 0x526176 );
                colours[ImGuiCol_WindowBg]                     = rgb( 0xF3F6FA );
                colours[ImGuiCol_ChildBg]                      = rgb( 0xF3F6FA, 0.f );
                colours[ImGuiCol_PopupBg]                      = rgb( 0xF8FAFC );
                colours[ImGuiCol_Border]                       = rgb( 0xC9D3E0 );
                colours[ImGuiCol_BorderShadow]                 = rgb( 0x000000, 0.f );
                colours[ImGuiCol_FrameBg]                      = rgb( 0xFFFFFF );
                colours[ImGuiCol_FrameBgHovered]               = rgb( 0xEAF1FC );
                colours[ImGuiCol_FrameBgActive]                = rgb( 0xD7E6F9 );
                colours[ImGuiCol_TitleBg]                      = rgb( 0xE9EEF5 );
                colours[ImGuiCol_TitleBgActive]                = rgb( 0xDDE8F6 );
                colours[ImGuiCol_TitleBgCollapsed]             = rgb( 0xE9EEF5 );
                colours[ImGuiCol_MenuBarBg]                    = rgb( 0xF8FAFC );
                colours[ImGuiCol_ScrollbarBg]                  = rgb( 0xECF0F6 );
                colours[ImGuiCol_ScrollbarGrab]                = rgb( 0xBAC8DA );
                colours[ImGuiCol_ScrollbarGrabHovered]         = rgb( 0x9DACC1 );
                colours[ImGuiCol_ScrollbarGrabActive]          = rgb( 0x8296B0 );
                colours[ImGuiCol_CheckMark]                    = LIGHT_THEME_COLOURS._accent;
                colours[ImGuiCol_SliderGrab]                   = LIGHT_THEME_COLOURS._accent;
                colours[ImGuiCol_SliderGrabActive]             = rgb( 0x194894 );
                colours[ImGuiCol_Button]                       = rgb( 0xE9EEF5 );
                colours[ImGuiCol_ButtonHovered]                = rgb( 0xE4EEFF );
                colours[ImGuiCol_ButtonActive]                 = rgb( 0xD2E2FB );
                colours[ImGuiCol_Header]                       = rgb( 0xDEE7F4 );
                colours[ImGuiCol_HeaderHovered]                = rgb( 0xE3EEFF );
                colours[ImGuiCol_HeaderActive]                 = rgb( 0xD2E2FB );
                colours[ImGuiCol_Separator]                    = rgb( 0xC9D3E0 );
                colours[ImGuiCol_SeparatorHovered]             = LIGHT_THEME_COLOURS._accent;
                colours[ImGuiCol_SeparatorActive]              = rgb( 0x194894 );
                colours[ImGuiCol_ResizeGrip]                   = rgb( 0x2357B4, 0.2f );
                colours[ImGuiCol_ResizeGripHovered]            = rgb( 0x2357B4, 0.55f );
                colours[ImGuiCol_ResizeGripActive]             = rgb( 0x2357B4, 0.85f );
                colours[ImGuiCol_InputTextCursor]              = colours[ImGuiCol_Text];
                colours[ImGuiCol_Tab]                          = rgb( 0xE9EEF5 );
                colours[ImGuiCol_TabHovered]                   = rgb( 0xE4EEFF );
                colours[ImGuiCol_TabSelected]                  = rgb( 0xF8FAFC );
                colours[ImGuiCol_TabSelectedOverline]          = LIGHT_THEME_COLOURS._accent;
                colours[ImGuiCol_TabDimmed]                    = rgb( 0xE4EAF2 );
                colours[ImGuiCol_TabDimmedSelected]            = rgb( 0xECF1F7 );
                colours[ImGuiCol_TabDimmedSelectedOverline]    = rgb( 0x2357B4, 0.f );
                colours[ImGuiCol_DockingPreview]               = rgb( 0x2357B4, 0.45f );
                colours[ImGuiCol_DockingEmptyBg]               = rgb( 0xE4EAF2 );
                colours[ImGuiCol_TableHeaderBg]                = rgb( 0xE9EEF5 );
                colours[ImGuiCol_TableBorderStrong]            = rgb( 0xC9D3E0 );
                colours[ImGuiCol_TableBorderLight]             = rgb( 0xDCE4EE );
                colours[ImGuiCol_TableRowBgAlt]                = rgb( 0x213B60, 0.04f );
                colours[ImGuiCol_TextLink]                     = LIGHT_THEME_COLOURS._accent;
                colours[ImGuiCol_TextSelectedBg]               = rgb( 0x2357B4, 0.25f );
                colours[ImGuiCol_DragDropTarget]               = LIGHT_THEME_COLOURS._paused;
                colours[ImGuiCol_NavCursor]                    = LIGHT_THEME_COLOURS._accent;
                colours[ImGuiCol_ModalWindowDimBg]             = rgb( 0x172536, 0.38f );
                return;
            }

            colours[ImGuiCol_Text]                      = rgb( 0xD8DBE2 );
            colours[ImGuiCol_TextDisabled]              = rgb( 0x7A808C );
            colours[ImGuiCol_WindowBg]                  = rgb( 0x1E2026 );
            colours[ImGuiCol_ChildBg]                   = rgb( 0x1E2026, 0.f );
            colours[ImGuiCol_PopupBg]                   = rgb( 0x23262D );
            colours[ImGuiCol_Border]                    = rgb( 0x343842 );
            colours[ImGuiCol_BorderShadow]              = rgb( 0x000000, 0.f );
            colours[ImGuiCol_FrameBg]                   = rgb( 0x2A2E36 );
            colours[ImGuiCol_FrameBgHovered]            = rgb( 0x333843 );
            colours[ImGuiCol_FrameBgActive]             = rgb( 0x3A404C );
            colours[ImGuiCol_TitleBg]                   = rgb( 0x16181C );
            colours[ImGuiCol_TitleBgActive]             = rgb( 0x1B1D22 );
            colours[ImGuiCol_TitleBgCollapsed]          = rgb( 0x16181C );
            colours[ImGuiCol_MenuBarBg]                 = rgb( 0x16181C );
            colours[ImGuiCol_ScrollbarBg]               = rgb( 0x1A1C21 );
            colours[ImGuiCol_ScrollbarGrab]             = rgb( 0x3A3F4A );
            colours[ImGuiCol_ScrollbarGrabHovered]      = rgb( 0x4A5060 );
            colours[ImGuiCol_ScrollbarGrabActive]       = rgb( 0x566070 );
            colours[ImGuiCol_CheckMark]                 = DARK_THEME_COLOURS._accent;
            colours[ImGuiCol_SliderGrab]                = DARK_THEME_COLOURS._accent;
            colours[ImGuiCol_SliderGrabActive]          = rgb( 0x6FA3FF );
            colours[ImGuiCol_Button]                    = rgb( 0x2C3038 );
            colours[ImGuiCol_ButtonHovered]             = rgb( 0x363B45 );
            colours[ImGuiCol_ButtonActive]              = rgb( 0x2F5FA8 );
            colours[ImGuiCol_Header]                    = rgb( 0x2B3A52 );
            colours[ImGuiCol_HeaderHovered]             = rgb( 0x34496A );
            colours[ImGuiCol_HeaderActive]              = rgb( 0x3C5680 );
            colours[ImGuiCol_Separator]                 = rgb( 0x343842 );
            colours[ImGuiCol_SeparatorHovered]          = DARK_THEME_COLOURS._accent;
            colours[ImGuiCol_SeparatorActive]           = rgb( 0x6FA3FF );
            colours[ImGuiCol_ResizeGrip]                = rgb( 0x4C8DF6, 0.2f );
            colours[ImGuiCol_ResizeGripHovered]         = rgb( 0x4C8DF6, 0.6f );
            colours[ImGuiCol_ResizeGripActive]          = rgb( 0x4C8DF6, 0.9f );
            colours[ImGuiCol_InputTextCursor]           = colours[ImGuiCol_Text];
            colours[ImGuiCol_Tab]                       = rgb( 0x1B1D22 );
            colours[ImGuiCol_TabHovered]                = rgb( 0x2B3A52 );
            colours[ImGuiCol_TabSelected]               = rgb( 0x262A31 );
            colours[ImGuiCol_TabSelectedOverline]       = DARK_THEME_COLOURS._accent;
            colours[ImGuiCol_TabDimmed]                 = rgb( 0x18191E );
            colours[ImGuiCol_TabDimmedSelected]         = rgb( 0x22252B );
            colours[ImGuiCol_TabDimmedSelectedOverline] = rgb( 0x4C8DF6, 0.f );
            colours[ImGuiCol_DockingPreview]            = rgb( 0x4C8DF6, 0.5f );
            colours[ImGuiCol_DockingEmptyBg]            = rgb( 0x16181C );
            colours[ImGuiCol_TableHeaderBg]             = rgb( 0x262A31 );
            colours[ImGuiCol_TableBorderStrong]         = rgb( 0x343842 );
            colours[ImGuiCol_TableBorderLight]          = rgb( 0x2A2E36 );
            colours[ImGuiCol_TableRowBgAlt]             = rgb( 0xFFFFFF, 0.03f );
            colours[ImGuiCol_TextLink]                  = DARK_THEME_COLOURS._accent;
            colours[ImGuiCol_TextSelectedBg]            = rgb( 0x4C8DF6, 0.35f );
            colours[ImGuiCol_DragDropTarget]            = DARK_THEME_COLOURS._paused;
            colours[ImGuiCol_NavCursor]                 = DARK_THEME_COLOURS._accent;
            colours[ImGuiCol_ModalWindowDimBg]          = rgb( 0x000000, 0.55f );
        }

        static bool ColouredButton( const char* label, const ImVec2& size, const ImVec4& colour )
        {
            const bool light = &ThemeColours::Current() == &LIGHT_THEME_COLOURS;
            if ( light )
            {
                ImGui::PushStyleColor( ImGuiCol_Text, ImVec4( 1.f, 1.f, 1.f, 1.f ) );
            }
            ImGui::PushStyleColor( ImGuiCol_Button, ImVec4( colour.x * 0.72f, colour.y * 0.72f, colour.z * 0.72f, colour.w ) );
            ImGui::PushStyleColor( ImGuiCol_ButtonHovered, colour );
            ImGui::PushStyleColor( ImGuiCol_ButtonActive, ImVec4( colour.x * 0.58f, colour.y * 0.58f, colour.z * 0.58f, colour.w ) );
            const bool pressed = ImGui::Button( label, size );
            ImGui::PopStyleColor( light ? 4 : 3 );
            return pressed;
        }

        bool CancelButton( const char* label, const ImVec2& size )
        {
            if ( size.x > 0.f && ImGui::GetCursorPosX() <= ImGui::GetCursorStartPos().x )
            {
                // A window that fits its content could never shrink if the buttons followed its edge
                const ImGuiWindow* window = ImGui::GetCurrentWindow();
                const bool fitsContent = (window->Flags & ImGuiWindowFlags_AlwaysAutoResize) != 0;
                const F32 available = fitsContent ? window->DC.CursorMaxPos.x - window->DC.CursorPos.x : ImGui::GetContentRegionAvail().x;
                const F32 pairWidth = size.x * 2.f + ImGui::GetStyle().ItemSpacing.x;
                ImGui::SetCursorPosX( ImGui::GetCursorPosX() + std::max( available - pairWidth, 0.f ) );
            }
            return ImGui::Button( label, size );
        }

        bool ConfirmButton( const char* label, const ImVec2& size )
        {
            return ColouredButton( label, size, ThemeColours::Current()._playing );
        }

        bool DangerButton( const char* label, const ImVec2& size )
        {
            return ColouredButton( label, size, ThemeColours::Current()._danger );
        }
    }
}
