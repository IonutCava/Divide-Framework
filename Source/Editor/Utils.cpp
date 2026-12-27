// Copyright (c) 2026 DIVIDE-Studio
// Copyright (c) 2009-2026 Ionut Cava

#include "Headers/Utils.h"

#include "Platform/File/Headers/FileManagement.h"

#include <imgui_internal.h>
#include <imgui_stdlib.h>

#include <ranges>

namespace Divide
{
    namespace
    {
        static I32 g_lastComponentWidhtPushCount = 0;
        static bool g_isBoldButtonPushed = false;
        static bool g_isNarrowLabelWidthPushed = false;
        static const char* g_pushedTooltip = "";
        constexpr const char* IMAGE_FILE_PAYLOAD = "ImageFile";

        [[nodiscard]] constexpr bool HoldsFloatingPointValues( const PushConstantType type ) noexcept
        {
            switch ( type )
            {
                case PushConstantType::FLOAT:
                case PushConstantType::DOUBLE:
                case PushConstantType::VEC2:
                case PushConstantType::VEC3:
                case PushConstantType::VEC4:
                case PushConstantType::DVEC2:
                case PushConstantType::DVEC3:
                case PushConstantType::DVEC4:
                case PushConstantType::MAT2:
                case PushConstantType::MAT3:
                case PushConstantType::MAT4:
                case PushConstantType::DMAT2:
                case PushConstantType::DMAT3:
                case PushConstantType::DMAT4:
                case PushConstantType::FCOLOUR3:
                case PushConstantType::FCOLOUR4:
                    return true;

                case PushConstantType::BOOL:
                case PushConstantType::INT:
                case PushConstantType::UINT:
                case PushConstantType::IVEC2:
                case PushConstantType::IVEC3:
                case PushConstantType::IVEC4:
                case PushConstantType::UVEC2:
                case PushConstantType::UVEC3:
                case PushConstantType::UVEC4:
                case PushConstantType::IMAT2:
                case PushConstantType::IMAT3:
                case PushConstantType::IMAT4:
                case PushConstantType::UMAT2:
                case PushConstantType::UMAT3:
                case PushConstantType::UMAT4:
                case PushConstantType::COUNT:
                default:
                    break;
            }

            return false;
        }
    }
} //namespace Divide

namespace ImGui
{
    bool InputDoubleN( const char* label, double* v, const int components, const char* display_format, const ImGuiInputTextFlags extra_flags )
    {
        const ImGuiWindow* window = GetCurrentWindow();
        if ( window->SkipItems )
            return false;

        const ImGuiContext& g = *GImGui;
        bool value_changed = false;
        BeginGroup();
        PushID( label );
        PushMultiItemsWidths( components, CalcItemWidth() );
        for ( int i = 0; i < components; i++ )
        {
            PushID( i );
            value_changed |= InputDouble( "##v", &v[i], 0.0, 0.0, display_format, extra_flags );
            SameLine( 0, g.Style.ItemInnerSpacing.x );
            PopID();
            PopItemWidth();
        }
        PopID();

        TextUnformatted( label, FindRenderedTextEnd( label ) );
        EndGroup();

        return value_changed;
    }

    bool InputDouble2( const char* label, double v[2], const char* display_format, const ImGuiInputTextFlags extra_flags )
    {
        return InputDoubleN( label, v, 2, display_format, extra_flags );
    }

    bool InputDouble3( const char* label, double v[3], const char* display_format, const ImGuiInputTextFlags extra_flags )
    {
        return InputDoubleN( label, v, 3, display_format, extra_flags );
    }

    bool InputDouble4( const char* label, double v[4], const char* display_format, const ImGuiInputTextFlags extra_flags )
    {
        return InputDoubleN( label, v, 4, display_format, extra_flags );
    }
}

namespace Divide
{

    ImGuiKey DivideKeyToImGuiKey( const Input::KeyCode key ) noexcept
    {
        switch ( key )
        {
            case Input::KeyCode::KC_TAB: return ImGuiKey_Tab;
            case Input::KeyCode::KC_LEFT: return ImGuiKey_LeftArrow;
            case Input::KeyCode::KC_RIGHT: return ImGuiKey_RightArrow;
            case Input::KeyCode::KC_UP: return ImGuiKey_UpArrow;
            case Input::KeyCode::KC_DOWN: return ImGuiKey_DownArrow;
            case Input::KeyCode::KC_PGUP: return ImGuiKey_PageUp;
            case Input::KeyCode::KC_PGDOWN: return ImGuiKey_PageDown;
            case Input::KeyCode::KC_HOME: return ImGuiKey_Home;
            case Input::KeyCode::KC_END: return ImGuiKey_End;
            case Input::KeyCode::KC_INSERT: return ImGuiKey_Insert;
            case Input::KeyCode::KC_DELETE: return ImGuiKey_Delete;
            case Input::KeyCode::KC_BACK: return ImGuiKey_Backspace;
            case Input::KeyCode::KC_SPACE: return ImGuiKey_Space;
            case Input::KeyCode::KC_RETURN: return ImGuiKey_Enter;
            case Input::KeyCode::KC_ESCAPE: return ImGuiKey_Escape;
            case Input::KeyCode::KC_APOSTROPHE: return ImGuiKey_Apostrophe;
            case Input::KeyCode::KC_COMMA: return ImGuiKey_Comma;
            case Input::KeyCode::KC_MINUS: return ImGuiKey_Minus;
            case Input::KeyCode::KC_PERIOD: return ImGuiKey_Period;
            case Input::KeyCode::KC_SLASH: return ImGuiKey_Slash;
            case Input::KeyCode::KC_SEMICOLON: return ImGuiKey_Semicolon;
            case Input::KeyCode::KC_EQUALS: return ImGuiKey_Equal;
            case Input::KeyCode::KC_LBRACKET: return ImGuiKey_LeftBracket;
            case Input::KeyCode::KC_BACKSLASH: return ImGuiKey_Backslash;
            case Input::KeyCode::KC_RBRACKET: return ImGuiKey_RightBracket;
            case Input::KeyCode::KC_GRAVE: return ImGuiKey_GraveAccent;
            case Input::KeyCode::KC_CAPITAL: return ImGuiKey_CapsLock;
            case Input::KeyCode::KC_SCROLL: return ImGuiKey_ScrollLock;
            case Input::KeyCode::KC_NUMLOCK: return ImGuiKey_NumLock;
            case Input::KeyCode::KC_PRINTSCREEN: return ImGuiKey_PrintScreen;
            case Input::KeyCode::KC_PAUSE: return ImGuiKey_Pause;
            case Input::KeyCode::KC_NUMPAD0: return ImGuiKey_Keypad0;
            case Input::KeyCode::KC_NUMPAD1: return ImGuiKey_Keypad1;
            case Input::KeyCode::KC_NUMPAD2: return ImGuiKey_Keypad2;
            case Input::KeyCode::KC_NUMPAD3: return ImGuiKey_Keypad3;
            case Input::KeyCode::KC_NUMPAD4: return ImGuiKey_Keypad4;
            case Input::KeyCode::KC_NUMPAD5: return ImGuiKey_Keypad5;
            case Input::KeyCode::KC_NUMPAD6: return ImGuiKey_Keypad6;
            case Input::KeyCode::KC_NUMPAD7: return ImGuiKey_Keypad7;
            case Input::KeyCode::KC_NUMPAD8: return ImGuiKey_Keypad8;
            case Input::KeyCode::KC_NUMPAD9: return ImGuiKey_Keypad9;
            case Input::KeyCode::KC_DECIMAL: return ImGuiKey_KeypadDecimal;
            case Input::KeyCode::KC_DIVIDE: return ImGuiKey_KeypadDivide;
            case Input::KeyCode::KC_MULTIPLY: return ImGuiKey_KeypadMultiply;
            case Input::KeyCode::KC_SUBTRACT: return ImGuiKey_KeypadSubtract;
            case Input::KeyCode::KC_ADD: return ImGuiKey_KeypadAdd;
            case Input::KeyCode::KC_NUMPADENTER: return ImGuiKey_KeypadEnter;
            case Input::KeyCode::KC_NUMPADEQUALS: return ImGuiKey_KeypadEqual;
            case Input::KeyCode::KC_LCONTROL: return ImGuiKey_LeftCtrl;
            case Input::KeyCode::KC_LSHIFT: return ImGuiKey_LeftShift;
            case Input::KeyCode::KC_LMENU: return ImGuiKey_LeftAlt;
            case Input::KeyCode::KC_LWIN: return ImGuiKey_LeftSuper;
            case Input::KeyCode::KC_RCONTROL: return ImGuiKey_RightCtrl;
            case Input::KeyCode::KC_RSHIFT: return ImGuiKey_RightShift;
            case Input::KeyCode::KC_RMENU: return ImGuiKey_RightAlt;
            case Input::KeyCode::KC_RWIN: return ImGuiKey_RightSuper;
            case Input::KeyCode::KC_APPS: return ImGuiKey_Menu;
            case Input::KeyCode::KC_0: return ImGuiKey_0;
            case Input::KeyCode::KC_1: return ImGuiKey_1;
            case Input::KeyCode::KC_2: return ImGuiKey_2;
            case Input::KeyCode::KC_3: return ImGuiKey_3;
            case Input::KeyCode::KC_4: return ImGuiKey_4;
            case Input::KeyCode::KC_5: return ImGuiKey_5;
            case Input::KeyCode::KC_6: return ImGuiKey_6;
            case Input::KeyCode::KC_7: return ImGuiKey_7;
            case Input::KeyCode::KC_8: return ImGuiKey_8;
            case Input::KeyCode::KC_9: return ImGuiKey_9;
            case Input::KeyCode::KC_A: return ImGuiKey_A;
            case Input::KeyCode::KC_B: return ImGuiKey_B;
            case Input::KeyCode::KC_C: return ImGuiKey_C;
            case Input::KeyCode::KC_D: return ImGuiKey_D;
            case Input::KeyCode::KC_E: return ImGuiKey_E;
            case Input::KeyCode::KC_F: return ImGuiKey_F;
            case Input::KeyCode::KC_G: return ImGuiKey_G;
            case Input::KeyCode::KC_H: return ImGuiKey_H;
            case Input::KeyCode::KC_I: return ImGuiKey_I;
            case Input::KeyCode::KC_J: return ImGuiKey_J;
            case Input::KeyCode::KC_K: return ImGuiKey_K;
            case Input::KeyCode::KC_L: return ImGuiKey_L;
            case Input::KeyCode::KC_M: return ImGuiKey_M;
            case Input::KeyCode::KC_N: return ImGuiKey_N;
            case Input::KeyCode::KC_O: return ImGuiKey_O;
            case Input::KeyCode::KC_P: return ImGuiKey_P;
            case Input::KeyCode::KC_Q: return ImGuiKey_Q;
            case Input::KeyCode::KC_R: return ImGuiKey_R;
            case Input::KeyCode::KC_S: return ImGuiKey_S;
            case Input::KeyCode::KC_T: return ImGuiKey_T;
            case Input::KeyCode::KC_U: return ImGuiKey_U;
            case Input::KeyCode::KC_V: return ImGuiKey_V;
            case Input::KeyCode::KC_W: return ImGuiKey_W;
            case Input::KeyCode::KC_X: return ImGuiKey_X;
            case Input::KeyCode::KC_Y: return ImGuiKey_Y;
            case Input::KeyCode::KC_Z: return ImGuiKey_Z;
            case Input::KeyCode::KC_F1: return ImGuiKey_F1;
            case Input::KeyCode::KC_F2: return ImGuiKey_F2;
            case Input::KeyCode::KC_F3: return ImGuiKey_F3;
            case Input::KeyCode::KC_F4: return ImGuiKey_F4;
            case Input::KeyCode::KC_F5: return ImGuiKey_F5;
            case Input::KeyCode::KC_F6: return ImGuiKey_F6;
            case Input::KeyCode::KC_F7: return ImGuiKey_F7;
            case Input::KeyCode::KC_F8: return ImGuiKey_F8;
            case Input::KeyCode::KC_F9: return ImGuiKey_F9;
            case Input::KeyCode::KC_F10: return ImGuiKey_F10;
            case Input::KeyCode::KC_F11: return ImGuiKey_F11;
            case Input::KeyCode::KC_F12: return ImGuiKey_F12;

            case Input::KeyCode::KC_SYSRQ: break;//PrintScreen?
            case Input::KeyCode::KC_UNASSIGNED:
            case Input::KeyCode::KC_OEM_102:
            case Input::KeyCode::KC_F13:
            case Input::KeyCode::KC_F14:
            case Input::KeyCode::KC_F15:
            case Input::KeyCode::KC_KANA:
            case Input::KeyCode::KC_ABNT_C1:
            case Input::KeyCode::KC_CONVERT:
            case Input::KeyCode::KC_NOCONVERT:
            case Input::KeyCode::KC_YEN:
            case Input::KeyCode::KC_ABNT_C2:
            case Input::KeyCode::KC_PREVTRACK:
            case Input::KeyCode::KC_AT:
            case Input::KeyCode::KC_COLON:
            case Input::KeyCode::KC_UNDERLINE:
            case Input::KeyCode::KC_KANJI:
            case Input::KeyCode::KC_STOP:
            case Input::KeyCode::KC_AX:
            case Input::KeyCode::KC_UNLABELED:
            case Input::KeyCode::KC_NEXTTRACK:
            case Input::KeyCode::KC_MUTE:
            case Input::KeyCode::KC_CALCULATOR:
            case Input::KeyCode::KC_PLAYPAUSE:
            case Input::KeyCode::KC_MEDIASTOP:
            case Input::KeyCode::KC_TWOSUPERIOR:
            case Input::KeyCode::KC_VOLUMEDOWN:
            case Input::KeyCode::KC_VOLUMEUP:
            case Input::KeyCode::KC_WEBHOME:
            case Input::KeyCode::KC_NUMPADCOMMA:
            case Input::KeyCode::KC_POWER:
            case Input::KeyCode::KC_SLEEP:
            case Input::KeyCode::KC_WAKE:
            case Input::KeyCode::KC_WEBSEARCH:
            case Input::KeyCode::KC_WEBFAVORITES:
            case Input::KeyCode::KC_WEBREFRESH:
            case Input::KeyCode::KC_WEBSTOP:
            case Input::KeyCode::KC_WEBFORWARD:
            case Input::KeyCode::KC_WEBBACK:
            case Input::KeyCode::KC_MYCOMPUTER:
            case Input::KeyCode::KC_MAIL:
            default:
            case Input::KeyCode::KC_MEDIASELECT: break;
        }

        return ImGuiKey_None;
    }
    namespace Util
    {
        F32 GetLineHeight() noexcept
        {
            return GImGui->FontSize + GImGui->Style.FramePadding.y * 2.f;
        }

        void AddUnderLine()
        {
            ImVec2 min = ImGui::GetItemRectMin();
            const ImVec2 max = ImGui::GetItemRectMax();
            min.y = max.y;
            ImGui::GetWindowDrawList()->AddLine( min, max, ImGui::GetColorU32( ImGuiCol_Text ), 1.0f );
        }

        void BeginPropertyTable( const I32 numComponents, const char* label )
        {
            ImFont* boldFont = ImGui::GetIO().Fonts->Fonts[1];

            ImGui::PushID( label );
            ImGui::Columns( 2 );
            ImGui::SetColumnWidth( 0, g_isNarrowLabelWidthPushed ? LabelColumnWidthNarrow : LabelColumnWidth );
            ImGui::PushFont( boldFont, 0.f );
            ImGui::TextUnformatted( label );
            if ( ImGui::IsItemHovered( ImGuiHoveredFlags_AllowWhenDisabled ) )
            {
                if ( Util::IsPushedTooltip() )
                {
                    ImGui::SetTooltip( "%s", Util::PushedToolTip() );
                }
                else
                {
                    ImGui::SetTooltip( "%s", label );
                }
            }

            ImGui::PopFont();
            ImGui::NextColumn();
            if ( numComponents == 1 )
            {
                ImGui::PushItemWidth( ImGui::CalcItemWidth() );
            }
            else
            {
                ImGui::PushMultiItemsWidths( numComponents, ImGui::CalcItemWidth() );
            }
            g_lastComponentWidhtPushCount = numComponents;
        }

        void EndPropertyTable()
        {
            for ( I32 i = 0; i < g_lastComponentWidhtPushCount; ++i )
            {
                ImGui::PopItemWidth();
            }
            g_lastComponentWidhtPushCount = 0;
            ImGui::Columns( 1 );
            ImGui::PopID();
        }

        namespace
        {
            constexpr ThemeColours::Palette DARK_THEME_COLOURS{
                { 0.298f, 0.553f, 0.965f, 1.f },
                { 0.247f, 0.749f, 0.416f, 1.f },
                { 0.878f, 0.639f, 0.227f, 1.f },
                { 0.878f, 0.302f, 0.302f, 1.f },
            };
            constexpr ThemeColours::Palette LIGHT_THEME_COLOURS{
                { 0.137f, 0.341f, 0.706f, 1.f },
                { 0.094f, 0.404f, 0.224f, 1.f },
                { 0.525f, 0.306f, 0.035f, 1.f },
                { 0.702f, 0.149f, 0.188f, 1.f },
            };
        }

        const ThemeColours::Palette& ThemeColours::Current() noexcept
        {
            const ImVec4 background = ImGui::GetStyleColorVec4( ImGuiCol_WindowBg );
            const F32 luminance = background.x * 0.2126f + background.y * 0.7152f + background.z * 0.0722f;
            return luminance >= 0.5f ? LIGHT_THEME_COLOURS : DARK_THEME_COLOURS;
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

            style.WindowPadding = ImVec2( 8.f, 8.f );
            style.FramePadding = ImVec2( 8.f, 4.f );
            style.ItemSpacing = ImVec2( 8.f, 6.f );
            style.ItemInnerSpacing = ImVec2( 6.f, 4.f );
            style.IndentSpacing = 18.f;
            style.ScrollbarSize = 12.f;
            style.GrabMinSize = 10.f;
            style.WindowBorderSize = 1.f;
            style.ChildBorderSize = 1.f;
            style.PopupBorderSize = 1.f;
            style.FrameBorderSize = 1.f;
            style.TabBorderSize = 0.f;
            style.WindowRounding = 4.f;
            style.ChildRounding = 4.f;
            style.FrameRounding = 4.f;
            style.PopupRounding = 4.f;
            style.ScrollbarRounding = 6.f;
            style.GrabRounding = 4.f;
            style.TabRounding = 4.f;
            style.DisabledAlpha = 0.4f;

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

        ImVec4 BudgetColour( const F32 used, const F32 budget )
        {
            constexpr F32 greenUntil = 0.5f;
            const ThemeColours::Palette& palette = ThemeColours::Current();

            if ( budget <= 0.f )
            {
                return palette._danger;
            }

            const F32 spent = std::clamp( (used / budget - greenUntil) / (1.f - greenUntil), 0.f, 1.f );
            return spent < 0.5f ? ImLerp( palette._playing, palette._paused, spent * 2.f )
                                : ImLerp( palette._paused, palette._danger, spent * 2.f - 1.f );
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
            return ColouredButton( label, size, ThemeColours::Current()._danger );
        }

        bool ConfirmButton( const char* label, const ImVec2& size )
        {
            return ColouredButton( label, size, ThemeColours::Current()._playing );
        }

        bool AnchoredSliderInt( const char* label,
                                I32& value,
                                const I32 minValue,
                                const I32 maxValue,
                                const char* format,
                                AnchoredSliderState& state )
        {
            ImGuiWindow* window = ImGui::GetCurrentWindow();
            if ( window->SkipItems )
            {
                state._dragging = false;
                state._active = false;
                return false;
            }

            ImGuiContext& g = *GImGui;
            const ImGuiStyle& style = g.Style;
            const ImGuiID id = window->GetID( label );
            const F32 width = ImGui::CalcItemWidth();

            const ImVec2 labelSize = ImGui::CalcTextSize( label, nullptr, true );
            const ImRect frameBB( window->DC.CursorPos,
                                  window->DC.CursorPos + ImVec2( width, labelSize.y + style.FramePadding.y * 2.f ) );
            const ImRect totalBB( frameBB.Min,
                                  frameBB.Max + ImVec2( labelSize.x > 0.f ? style.ItemInnerSpacing.x + labelSize.x : 0.f, 0.f ) );

            ImGui::ItemSize( totalBB, style.FramePadding.y );
            if ( !ImGui::ItemAdd( totalBB, id, &frameBB, ImGuiItemFlags_Inputable ) )
            {
                if ( g.ActiveId != id )
                {
                    state._dragging = false;
                    state._active = false;
                }
                return false;
            }

            if ( format == nullptr )
            {
                format = ImGui::DataTypeGetInfo( ImGuiDataType_S32 )->PrintFmt;
            }

            const bool hovered = ImGui::ItemHoverable( frameBB, id, g.LastItemData.ItemFlags );
            bool tempInputIsActive = ImGui::TempInputIsActive( id );
            if ( !tempInputIsActive )
            {
                const bool clicked = hovered && ImGui::IsMouseClicked( ImGuiMouseButton_Left, ImGuiInputFlags_None, id );
                const bool makeActive = clicked || g.NavActivateId == id;
                if ( makeActive && clicked )
                {
                    ImGui::SetKeyOwner( ImGuiKey_MouseLeft, id );
                }
                if ( makeActive && (g.IO.KeyCtrl || (g.NavActivateId == id && (g.NavActivateFlags & ImGuiActivateFlags_PreferInput) != 0)) )
                {
                    tempInputIsActive = true;
                }
                if ( makeActive && !tempInputIsActive )
                {
                    ImGui::SetActiveID( id, window );
                    ImGui::SetFocusID( id, window );
                    ImGui::FocusWindow( window );
                    g.ActiveIdUsingNavDirMask |= (1 << ImGuiDir_Left) | (1 << ImGuiDir_Right);
                    g.ActiveIdSource = clicked ? ImGuiInputSource_Mouse : g.NavInputSource;
                    if ( clicked )
                    {
                        state._dragTrackMinX = frameBB.Min.x;
                        state._dragTrackMaxX = frameBB.Max.x;
                        state._dragGrabMinSize = style.GrabMinSize;
                        state._dragging = true;
                    }
                }
            }

            if ( tempInputIsActive )
            {
                state._dragging = false;
                const bool changed = ImGui::TempInputScalar( frameBB, id, label, ImGuiDataType_S32, &value, format, &minValue, &maxValue );
                state._active = (g.ActiveId == id) || ImGui::TempInputIsActive( id );
                return changed;
            }

            if ( g.ActiveId != id || !ImGui::IsMouseDown( ImGuiMouseButton_Left ) )
            {
                state._dragging = false;
            }

            const ImRect behaviorBB = state._dragging
                ? ImRect( state._dragTrackMinX, frameBB.Min.y, state._dragTrackMaxX, frameBB.Max.y )
                : frameBB;

            ImRect grabBB;
            // The grab size sets the usable track ends, so a drag keeps the size it started with
            const bool pinGrabSize = state._dragging;
            if ( pinGrabSize )
            {
                ImGui::PushStyleVar( ImGuiStyleVar_GrabMinSize, state._dragGrabMinSize );
            }
            const bool valueChanged = ImGui::SliderBehavior( behaviorBB,
                                                             id,
                                                             ImGuiDataType_S32,
                                                             &value,
                                                             &minValue,
                                                             &maxValue,
                                                             format,
                                                             ImGuiSliderFlags_AlwaysClamp,
                                                             &grabBB );
            if ( pinGrabSize )
            {
                ImGui::PopStyleVar();
            }
            if ( valueChanged )
            {
                ImGui::MarkItemEdited( id );
            }
            if ( g.ActiveId != id )
            {
                state._dragging = false;
            }
            state._active = (g.ActiveId == id);

            const ImU32 frameCol = ImGui::GetColorU32( g.ActiveId == id ? ImGuiCol_FrameBgActive
                                                     : hovered          ? ImGuiCol_FrameBgHovered
                                                                        : ImGuiCol_FrameBg );
            ImGui::RenderNavCursor( frameBB, id );
            ImGui::RenderFrame( frameBB.Min, frameBB.Max, frameCol, true, style.FrameRounding );

            if ( grabBB.Max.x > grabBB.Min.x )
            {
                ImRect visualGrab = grabBB;
                if ( state._dragging && behaviorBB.GetWidth() > 0.f )
                {
                    const F32 grabPadding = 2.f;
                    const F32 visualUsable = std::max( 0.f, frameBB.GetWidth() - grabPadding * 2.f );
                    const F32 grabWidth = std::clamp( grabBB.GetWidth() * (frameBB.GetWidth() / behaviorBB.GetWidth()),
                                                      std::min( style.GrabMinSize, visualUsable ),
                                                      visualUsable );
                    // A reversed range (min above max) has a negative span, which flips the track like SliderBehavior
                    // does. Subtracting in 64-bit integers first keeps close bounds of large magnitude apart.
                    const D64 span = to_D64( to_I64( maxValue ) - to_I64( minValue ) );
                    const F32 t = span != 0.0 ? to_F32( std::clamp( to_D64( to_I64( value ) - to_I64( minValue ) ) / span, 0.0, 1.0 ) ) : 0.f;
                    const F32 minX = frameBB.Min.x + grabPadding + t * (visualUsable - grabWidth);
                    visualGrab = ImRect( minX, frameBB.Min.y + grabPadding, minX + grabWidth, frameBB.Max.y - grabPadding );
                }
                window->DrawList->AddRectFilled( visualGrab.Min,
                                                 visualGrab.Max,
                                                 ImGui::GetColorU32( g.ActiveId == id ? ImGuiCol_SliderGrabActive : ImGuiCol_SliderGrab ),
                                                 style.GrabRounding );
            }

            char valueBuf[64];
            const char* valueBufEnd = valueBuf + ImGui::DataTypeFormatString( valueBuf, IM_ARRAYSIZE( valueBuf ), ImGuiDataType_S32, &value, format );
            ImGui::RenderTextClipped( frameBB.Min, frameBB.Max, valueBuf, valueBufEnd, nullptr, ImVec2( 0.5f, 0.5f ) );

            if ( labelSize.x > 0.f )
            {
                ImGui::RenderText( ImVec2( frameBB.Max.x + style.ItemInnerSpacing.x, frameBB.Min.y + style.FramePadding.y ), label );
            }

            return valueChanged;
        }

        void PushBoldFont()
        {
            if ( !g_isBoldButtonPushed )
            {
                ImGui::PushFont( ImGui::GetIO().Fonts->Fonts[1], 0.f );
                g_isBoldButtonPushed = true;
            }
        }

        void PopBoldFont()
        {
            if ( g_isBoldButtonPushed )
            {
                ImGui::PopFont();
                g_isBoldButtonPushed = false;
            }
        }

        void PushNarrowLabelWidth()
        {
            if ( !g_isNarrowLabelWidthPushed )
            {
                g_isNarrowLabelWidthPushed = true;
            }
        }

        void PopNarrowLabelWidth()
        {
            if ( g_isNarrowLabelWidthPushed )
            {
                g_isNarrowLabelWidthPushed = false;
            }
        }

        void PushTooltip( const char* tooltip )
        {
            g_pushedTooltip = tooltip;
        }

        void PopTooltip()
        {
            g_pushedTooltip = "";
        }

        [[nodiscard]] bool IsPushedTooltip()
        {
            return strlen( g_pushedTooltip ) > 0;
        }

        const char* PushedToolTip()
        {
            return g_pushedTooltip;
        }

        void PushButtonStyle( const bool bold,
                              const ImVec4 buttonColour,
                              const ImVec4 buttonColourHovered,
                              const ImVec4 buttonColourActive )
        {
            if ( bold )
            {
                PushBoldFont();
            }
            ImGui::PushStyleColor( ImGuiCol_Button, buttonColour );
            ImGui::PushStyleColor( ImGuiCol_ButtonHovered, buttonColourHovered );
            ImGui::PushStyleColor( ImGuiCol_ButtonActive, buttonColourActive );
        }

        void PopButtonStyle()
        {
            PopBoldFont();
            ImGui::PopStyleColor( 3 );
        }


        const char* GetFormat( ImGuiDataType dataType, const char* input, const bool hex )
        {
            if ( input == nullptr || strlen( input ) == 0 )
            {
                switch ( dataType )
                {
                    case ImGuiDataType_Float:  return "%.3f";
                    case ImGuiDataType_Double: return "%.6f";
                    case ImGuiDataType_S64:    return hex ? "%016llX" : "%lld";
                    case ImGuiDataType_U64:    return hex ? "%016llX" : "%llu";
                    case ImGuiDataType_U8:
                    case ImGuiDataType_U16:
                    case ImGuiDataType_U32:    return hex ? "%08X" : "%u";
                    default:                   return hex ? "%08X" : "%d";
                }
            }

            return input;
        }

        template<typename Colour>
        bool colourInputField( Editor& parent, EditorComponentField& field )
        {
            const Colour previous = field.get<Colour>();
            Colour value = previous;
            const char* name = field._name.c_str();
            BeginPropertyTable( 1, name );
            if ( field._readOnly )
            {
                ImGui::BeginDisabled();
            }

            ImGui::PushID( name );
            const U32 item = ImGui::GetID( "" );
            bool changed = false;
            if constexpr( std::is_same_v<Colour, FColour3> )
            {
                changed = ImGui::ColorEdit3( "", value._v, ImGuiColorEditFlags_DefaultOptions_ );
            }
            else
            {
                changed = ImGui::ColorEdit4( "", value._v, ImGuiColorEditFlags_DefaultOptions_ );
            }
            const bool activated = ImGui::IsItemActivated();
            const bool deactivated = ImGui::IsItemDeactivated();
            const bool deactivatedAfterEdit = ImGui::IsItemDeactivatedAfterEdit();
            ImGui::PopID();

            if ( field._readOnly )
            {
                ImGui::EndDisabled();
            }
            EndPropertyTable();
            if ( field._readOnly )
            {
                return false;
            }

            if ( changed && !COMPARE( value, previous ) )
            {
                field.set( value );
            }
            const Colour current = field.get<Colour>();
            NO_DESTROY static PropertyEditState<Colour> editState;
            RecordPropertyEdits( editState, activated ? item : 0u, deactivated ? item : 0u,
                                 deactivatedAfterEdit, false, previous, current,
                                 [&]( const Colour& oldValue, const Colour& newValue )
                                 {
                                     RegisterFieldUndo( parent, field, name, oldValue, newValue );
                                 } );
            return changed || !COMPARE( current, previous );
        }

        bool colourInput4( Editor& parent, EditorComponentField& field )
        {
            // Always use the field path so _undoOwnerGUID reaches UndoEntry (component-owned materials, etc.).
            return colourInputField<FColour4>( parent, field );
        }

        bool colourInput3( Editor& parent, EditorComponentField& field )
        {
            // Always use the field path so _undoOwnerGUID reaches UndoEntry (scene-owned fog, etc.).
            return colourInputField<FColour3>( parent, field );
        }

        namespace
        {
            class ScopedCentredText final : NonCopyable, NonMovable
            {
            public:
                ScopedCentredText( const char* label, const char* text, const F32 fieldWidth )
                {
                    const ImGuiID id = ImGui::GetID( label );
                    ImGuiInputTextState* state = ImGui::GetActiveID() == id ? ImGui::GetInputTextState( id ) : nullptr;
                    if ( state != nullptr && !(state->Flags & ImGuiInputTextFlags_ReadOnly) )
                    {
                        text = state->GetText();
                    }

                    const F32 defaultPadding = ImGui::GetStyle().FramePadding.x;
                    const F32 centredPadding = std::floor( (fieldWidth - ImGui::CalcTextSize( text ).x) * 0.5f );
                    if ( state != nullptr && centredPadding > defaultPadding )
                    {
                        state->Scroll.x = 0.f;
                    }
                    ImGui::PushStyleVarX( ImGuiStyleVar_FramePadding, std::max( centredPadding, defaultPadding ) );
                }

                ~ScopedCentredText()
                {
                    ImGui::PopStyleVar();
                }
            };

            using ScalarText = std::array<char, 64>;

            [[nodiscard]] ScalarText FormatScalar( const ImGuiDataType dataType, const void* data, const char* format )
            {
                ScalarText text{};
                ImGui::DataTypeFormatString( text.data(), to_I32( text.size() ), dataType, data, format != nullptr ? format : ImGui::DataTypeGetInfo( dataType )->PrintFmt );
                return text;
            }

            template<typename Function>
            [[nodiscard]] bool DrawComponents( const char* label, const I32 components, Function&& drawComponent )
            {
                const F32 spacing = ImGui::GetStyle().ItemInnerSpacing.x;

                bool changed = false;
                ImGui::BeginGroup();
                ImGui::PushID( label );
                ImGui::PushMultiItemsWidths( components, ImGui::CalcItemWidth() );
                for ( I32 i = 0; i < components; ++i )
                {
                    if ( i > 0 )
                    {
                        ImGui::SameLine( 0.f, spacing );
                    }
                    ImGui::PushID( i );
                    changed = drawComponent( i ) || changed;
                    ImGui::PopID();
                    ImGui::PopItemWidth();
                }
                ImGui::PopID();

                const char* labelEnd = ImGui::FindRenderedTextEnd( label );
                if ( label != labelEnd )
                {
                    ImGui::SameLine( 0.f, spacing );
                    ImGui::TextUnformatted( label, labelEnd );
                }
                ImGui::EndGroup();
                return changed;
            }
        }

        string FormatFieldValue( const ImGuiDataType dataType, const void* value, const char* format )
        {
            return FormatScalar( dataType, value, format ).data();
        }

        bool InputText( const char* label,
                        char* buffer,
                        const size_t bufferSize,
                        const ImGuiInputTextFlags flags,
                        const ImGuiInputTextCallback callback,
                        void* userData )
        {
            const ScopedCentredText centred( label, buffer, ImGui::CalcItemWidth() );
            return ImGui::InputText( label,      //label
                                     buffer,     //buf
                                     bufferSize, //buf_size
                                     flags,      //flags
                                     callback,   //callback
                                     userData ); //user_data
        }

        bool InputTextWithHint( const char* label, const char* hint, std::string& text, const ImGuiInputTextFlags flags )
        {
            const ScopedCentredText centred( label, text.empty() ? hint : text.c_str(), ImGui::CalcItemWidth() );
            return ImGui::InputTextWithHint( label, hint, &text, flags );
        }

        bool InputScalar( const char* label,
                          const ImGuiDataType dataType,
                          void* data,
                          const void* step,
                          const void* stepFast,
                          const char* format,
                          const ImGuiInputTextFlags flags )
        {
            const F32 stepButtonsWidth = step != nullptr ? (ImGui::GetFrameHeight() + ImGui::GetStyle().ItemInnerSpacing.x) * 2.f : 0.f;
            const ScopedCentredText centred( label, FormatScalar( dataType, data, format ).data(), ImGui::CalcItemWidth() - stepButtonsWidth );
            return ImGui::InputScalar( label,    //label
                                       dataType, //data_type
                                       data,     //p_data
                                       step,     //p_step
                                       stepFast, //p_step_fast
                                       format,   //format
                                       flags );  //flags
        }

        bool InputScalarN( const char* label,
                           const ImGuiDataType dataType,
                           void* data,
                           const I32 components,
                           const void* step,
                           const void* stepFast,
                           const char* format,
                           const ImGuiInputTextFlags flags )
        {
            const size_t componentSize = ImGui::DataTypeGetInfo( dataType )->Size;
            return DrawComponents( label, components, [data, componentSize, dataType, step, stepFast, format, flags]( const I32 i )
            {
                return InputScalar( "",                                                        //label
                                    dataType,                                                  //dataType
                                    static_cast<Byte*>( data ) + to_size( i ) * componentSize, //data
                                    step,                                                      //step
                                    stepFast,                                                  //stepFast
                                    format,                                                    //format
                                    flags );                                                   //flags
            } );
        }

        bool InputFloat( const char* label,
                         F32* value,
                         const F32 step,
                         const F32 stepFast,
                         const char* format,
                         const ImGuiInputTextFlags flags )
        {
            return InputScalar( label,                                //label
                                ImGuiDataType_Float,                  //dataType
                                value,                                //data
                                step > 0.f ? &step : nullptr,         //step
                                stepFast > 0.f ? &stepFast : nullptr, //stepFast
                                format,                               //format
                                flags );                              //flags
        }

        bool DragScalar( const char* label,
                         const ImGuiDataType dataType,
                         void* data,
                         const F32 speed,
                         const void* min,
                         const void* max,
                         const char* format,
                         const ImGuiSliderFlags flags )
        {
            const ScopedCentredText centred( label, FormatScalar( dataType, data, format ).data(), ImGui::CalcItemWidth() );
            return ImGui::DragScalar( label,    //label
                                      dataType, //data_type
                                      data,     //p_data
                                      speed,    //v_speed
                                      min,      //p_min
                                      max,      //p_max
                                      format,   //format
                                      flags );  //flags
        }

        bool SliderScalar( const char* label,
                           const ImGuiDataType dataType,
                           void* data,
                           const void* min,
                           const void* max,
                           const char* format,
                           const ImGuiSliderFlags flags )
        {
            const ScopedCentredText centred( label, FormatScalar( dataType, data, format ).data(), ImGui::CalcItemWidth() );
            return ImGui::SliderScalar( label,    //label
                                        dataType, //data_type
                                        data,     //p_data
                                        min,      //p_min
                                        max,      //p_max
                                        format,   //format
                                        flags );  //flags
        }

        bool SliderFloat( const char* label,
                          F32* value,
                          const F32 min,
                          const F32 max,
                          const char* format,
                          const ImGuiSliderFlags flags )
        {
            return SliderScalar( label,               //label
                                 ImGuiDataType_Float, //dataType
                                 value,               //data
                                 &min,                //min
                                 &max,                //max
                                 format,              //format
                                 flags );             //flags
        }

        bool SliderFloat2( const char* label,
                           F32 values[2],
                           const F32 min,
                           const F32 max,
                           const char* format,
                           const ImGuiSliderFlags flags )
        {
            return DrawComponents( label, 2, [values, min, max, format, flags]( const I32 i )
            {
                return SliderFloat( "",         //label
                                    &values[i], //value
                                    min,        //min
                                    max,        //max
                                    format,     //format
                                    flags );    //flags
            } );
        }

        bool SliderInt( const char* label,
                        I32* value,
                        const I32 min,
                        const I32 max,
                        const char* format,
                        const ImGuiSliderFlags flags )
        {
            return SliderScalar( label,             //label
                                 ImGuiDataType_S32, //dataType
                                 value,             //data
                                 &min,              //min
                                 &max,              //max
                                 format,            //format
                                 flags );           //flags
        }

        bool DrawTextFilter( ImGuiTextFilter& filter, const char* label, const F32 width )
        {
            const ScopedCentredText centred( label, filter.InputBuf, width != 0.f ? width : ImGui::CalcItemWidth() );
            return filter.Draw( label, width );
        }

        bool BeginCombo( const char* label, const char* preview, const ImGuiComboFlags flags )
        {
            DIVIDE_ASSERT( (flags & (ImGuiComboFlags_NoPreview | ImGuiComboFlags_NoArrowButton | ImGuiComboFlags_WidthFitPreview)) == 0 );

            const ImGuiWindow* window = ImGui::GetCurrentWindow();
            const ImVec2 padding = ImGui::GetStyle().FramePadding;
            const F32 height = ImGui::GetFrameHeight();
            const ImVec2 textStart = ImGui::GetCursorScreenPos() + padding;
            const ImVec2 previewEnd = ImGui::GetCursorScreenPos() + ImVec2( ImGui::CalcItemWidth() - height, height );

            const bool open = ImGui::BeginCombo( label, "", flags );
            if ( !window->SkipItems )
            {
                const ImRect clipRect( textStart, previewEnd );
                ImGui::RenderTextClippedEx( window->DrawList,                          //draw list
                                            textStart,                                 //min
                                            previewEnd - ImVec2( padding.x, 0.f ),     //max
                                            preview,                                   //text
                                            ImGui::FindRenderedTextEnd( preview ),     //text end
                                            nullptr,                                   //text size
                                            ImVec2( 0.5f, 0.f ),                       //align
                                            &clipRect );                               //clip rect
            }
            return open;
        }

        bool Combo( const char* label, I32* selection, const char* const items[], const I32 itemCount )
        {
            if ( !BeginCombo( label, *selection >= 0 && *selection < itemCount ? items[*selection] : "" ) )
            {
                return false;
            }

            bool changed = false;
            for ( I32 i = 0; i < itemCount; ++i )
            {
                const bool selected = i == *selection;
                ImGui::PushID( i );
                if ( ImGui::Selectable( items[i], selected ) && !selected )
                {
                    *selection = i;
                    changed = true;
                }
                if ( selected )
                {
                    ImGui::SetItemDefaultFocus();
                }
                ImGui::PopID();
            }
            ImGui::EndCombo();
            if ( changed )
            {
                ImGui::MarkItemEdited( ImGui::GetItemID() );
            }
            return changed;
        }

        bool IsImageFile( const ResourcePath& file )
        {
            return std::ranges::any_of( std::views::split( std::string_view{ IMAGE_FILE_EXTENSIONS }, ';' ), [&file]( const auto extension )
            {
                return hasExtension( file, std::string_view{ extension } );
            } );
        }

        void DragImageFile( const ResourcePath& file )
        {
            if ( ImGui::BeginDragDropSource() )
            {
                const string path = file.string();
                ImGui::SetDragDropPayload( IMAGE_FILE_PAYLOAD, path.c_str(), path.size() + 1u );
                ImGui::TextUnformatted( path.c_str() );
                ImGui::EndDragDropSource();
            }
        }

        ResourcePath ImageFileDroppedOnRow()
        {
            if ( !ImGui::IsDragDropActive() )
            {
                return {};
            }

            const ImGuiTable* table = ImGui::GetCurrentTable();
            ImRect row = ImGui::TableGetCellBgRect( table, 0 );
            row.Add( ImGui::TableGetCellBgRect( table, ImGui::TableGetColumnCount() - 1 ) );
            row.ClipWith( table->InnerClipRect );

            ResourcePath file;
            ImGui::PushClipRect( row.Min, row.Max, false ); // The current column would cut the row off
            if ( ImGui::BeginDragDropTargetCustom( row, ImGui::GetID( ImGui::TableGetRowIndex() ) ) )
            {
                if ( const ImGuiPayload* payload = ImGui::AcceptDragDropPayload( IMAGE_FILE_PAYLOAD ) )
                {
                    file = ResourcePath{ static_cast<const char*>( payload->Data ) };
                }
                ImGui::EndDragDropTarget();
            }
            ImGui::PopClipRect();
            return file;
        }

        void CenterNextWindow( const ImGuiCond condition )
        {
            const ImGuiViewport* main_viewport = ImGui::GetMainViewport();
            const ImVec2 workPos = main_viewport->WorkPos;
            const ImVec2 workSize = main_viewport->WorkSize;
            const ImVec2 targetPos = workPos + ImVec2( workSize.x * 0.5f, workSize.y * 0.5f );

            ImGui::SetNextWindowPos( targetPos, condition, ImVec2( 0.5f, 0.5f ) );
        }

        void OpenCenteredPopup( const char* name, const ImGuiPopupFlags popup_flags )
        {
            CenterNextWindow();
            ImGui::OpenPopup( name, popup_flags );
        }

        void PrintColouredText( const std::string_view text, const ImVec4& colour )
        {
            ImGui::PushStyleColor( ImGuiCol_Text, colour );
            ImGui::TextUnformatted( text.data(), text.data() + text.length());
            ImGui::PopStyleColor();
        }

        ImGuiInputTextFlags GetDefaultFlagsForSettings( const bool readOnly, const bool hex, [[maybe_unused]] const bool isSlider )
        {
            return ImGuiInputTextFlags_CharsNoBlank |
                   (hex ? ImGuiInputTextFlags_CharsHexadecimal : ImGuiInputTextFlags_CharsDecimal) |
                   (readOnly ? ImGuiInputTextFlags_ReadOnly : 0u);
        }

        ImGuiInputTextFlags GetDefaultFlagsForField( const EditorComponentField& field )
        {
            ImGuiInputTextFlags flags = GetDefaultFlagsForSettings( field._readOnly, field._hexadecimal, field._type == EditorComponentFieldType::SLIDER_TYPE );
            if ( !field._hexadecimal && HoldsFloatingPointValues( field._basicType ) )
            {
                flags = (flags & ~ImGuiInputTextFlags_CharsDecimal) | ImGuiInputTextFlags_CharsScientific;
            }
            return flags;
        }
    } //namespace Util
} //namespace Divide
