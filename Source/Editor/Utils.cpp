// Copyright (c) 2026 DIVIDE-Studio
// Copyright (c) 2009-2026 Ionut Cava

#include "Headers/Utils.h"

#include <imgui_internal.h>

namespace Divide
{
    namespace
    {
        static I32 g_lastComponentWidhtPushCount = 0;
        static bool g_isBoldButtonPushed = false;
        static bool g_isNarrowLabelWidthPushed = false;
        static const char* g_pushedTooltip = "";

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
            ImGui::Text( label );
            if ( ImGui::IsItemHovered( ImGuiHoveredFlags_AllowWhenDisabled ) )
            {
                if ( Util::IsPushedTooltip() )
                {
                    ImGui::SetTooltip( Util::PushedToolTip() );
                }
                else
                {
                    ImGui::SetTooltip( label );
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
            if ( themeIndex >= 0 && themeIndex < ImGuiStyle_Count )
            {
                ImGui::ResetStyle( themeIndex );
                return;
            }

            ImGuiStyle& style = ImGui::GetStyle();
            style = ImGuiStyle();
            ImGui::StyleColorsDark( &style );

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
            colours[ImGuiCol_CheckMark]                 = ThemeColours::Accent;
            colours[ImGuiCol_SliderGrab]                = ThemeColours::Accent;
            colours[ImGuiCol_SliderGrabActive]          = rgb( 0x6FA3FF );
            colours[ImGuiCol_Button]                    = rgb( 0x2C3038 );
            colours[ImGuiCol_ButtonHovered]             = rgb( 0x363B45 );
            colours[ImGuiCol_ButtonActive]              = rgb( 0x2F5FA8 );
            colours[ImGuiCol_Header]                    = rgb( 0x2B3A52 );
            colours[ImGuiCol_HeaderHovered]             = rgb( 0x34496A );
            colours[ImGuiCol_HeaderActive]              = rgb( 0x3C5680 );
            colours[ImGuiCol_Separator]                 = rgb( 0x343842 );
            colours[ImGuiCol_SeparatorHovered]          = ThemeColours::Accent;
            colours[ImGuiCol_SeparatorActive]           = rgb( 0x6FA3FF );
            colours[ImGuiCol_ResizeGrip]                = rgb( 0x4C8DF6, 0.2f );
            colours[ImGuiCol_ResizeGripHovered]         = rgb( 0x4C8DF6, 0.6f );
            colours[ImGuiCol_ResizeGripActive]          = rgb( 0x4C8DF6, 0.9f );
            colours[ImGuiCol_InputTextCursor]           = colours[ImGuiCol_Text];
            colours[ImGuiCol_Tab]                       = rgb( 0x1B1D22 );
            colours[ImGuiCol_TabHovered]                = rgb( 0x2B3A52 );
            colours[ImGuiCol_TabSelected]               = rgb( 0x262A31 );
            colours[ImGuiCol_TabSelectedOverline]       = ThemeColours::Accent;
            colours[ImGuiCol_TabDimmed]                 = rgb( 0x18191E );
            colours[ImGuiCol_TabDimmedSelected]         = rgb( 0x22252B );
            colours[ImGuiCol_TabDimmedSelectedOverline] = rgb( 0x4C8DF6, 0.f );
            colours[ImGuiCol_DockingPreview]            = rgb( 0x4C8DF6, 0.5f );
            colours[ImGuiCol_DockingEmptyBg]            = rgb( 0x16181C );
            colours[ImGuiCol_TableHeaderBg]             = rgb( 0x262A31 );
            colours[ImGuiCol_TableBorderStrong]         = rgb( 0x343842 );
            colours[ImGuiCol_TableBorderLight]          = rgb( 0x2A2E36 );
            colours[ImGuiCol_TableRowBgAlt]             = rgb( 0xFFFFFF, 0.03f );
            colours[ImGuiCol_TextLink]                  = ThemeColours::Accent;
            colours[ImGuiCol_TextSelectedBg]            = rgb( 0x4C8DF6, 0.35f );
            colours[ImGuiCol_DragDropTarget]            = ThemeColours::Paused;
            colours[ImGuiCol_NavCursor]                 = ThemeColours::Accent;
            colours[ImGuiCol_ModalWindowDimBg]          = rgb( 0x000000, 0.55f );
        }

        const char* const* EditorThemeNames()
        {
            static const std::array<const char*, EditorTheme::COUNT> names = []()
            {
                std::array<const char*, EditorTheme::COUNT> ret{};
                const char** vendored = ImGui::GetDefaultStyleNames();
                for ( I32 i = 0; i < ImGuiStyle_Count; ++i )
                {
                    ret[i] = vendored[i];
                }
                ret[EditorTheme::DIVIDE_DARK] = "Divide Dark";
                return ret;
            }();
            return names.data();
        }

        static bool ColouredButton( const char* label, const ImVec2& size, const ImVec4& colour )
        {
            ImGui::PushStyleColor( ImGuiCol_Button, ImVec4( colour.x * 0.72f, colour.y * 0.72f, colour.z * 0.72f, colour.w ) );
            ImGui::PushStyleColor( ImGuiCol_ButtonHovered, colour );
            ImGui::PushStyleColor( ImGuiCol_ButtonActive, ImVec4( colour.x * 0.58f, colour.y * 0.58f, colour.z * 0.58f, colour.w ) );
            const bool pressed = ImGui::Button( label, size );
            ImGui::PopStyleColor( 3 );
            return pressed;
        }

        bool CancelButton( const char* label, const ImVec2& size )
        {
            return ColouredButton( label, size, ThemeColours::Danger );
        }

        bool ConfirmButton( const char* label, const ImVec2& size )
        {
            return ColouredButton( label, size, ThemeColours::Playing );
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
                const auto unsignedType = [dataType]()
                {
                    return dataType == ImGuiDataType_U8 || dataType == ImGuiDataType_U16 || dataType == ImGuiDataType_U32 || dataType == ImGuiDataType_U64;
                };

                return dataType == ImGuiDataType_Float ? "%.3f"
                    : dataType == ImGuiDataType_Double ? "%.6f"
                    : hex ? "%08X" : (unsignedType() ? "%u" : "%d");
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
            if ( field._onUndoRedo )
            {
                return colourInputField<FColour4>( parent, field );
            }
            FColour4 val = field.get<FColour4>();
            // Capture stable setter pieces by value: release-frame undo outlives this field.
            const auto setter = [data = field._data, dataSetter = field._dataSetter, userData = field._userData]( const FColour4& col )
            {
                if ( dataSetter != nullptr )
                {
                    dataSetter( &col, userData );
                    return true;
                }
                if ( data != nullptr )
                {
                    *static_cast<FColour4*>( data ) = col;
                    return true;
                }
                return false;
            };

            return colourInput4( parent, field._name.c_str(), val, field._readOnly, setter );
        }

        bool colourInput3( Editor& parent, EditorComponentField& field )
        {
            if ( field._onUndoRedo )
            {
                return colourInputField<FColour3>( parent, field );
            }
            FColour3 val = field.get<FColour3>();
            // Capture stable setter pieces by value: release-frame undo outlives this field.
            const auto setter = [data = field._data, dataSetter = field._dataSetter, userData = field._userData]( const FColour3& col )
            {
                if ( dataSetter != nullptr )
                {
                    dataSetter( &col, userData );
                    return true;
                }
                if ( data != nullptr )
                {
                    *static_cast<FColour3*>( data ) = col;
                    return true;
                }
                return false;
            };

            return colourInput3( parent, field._name.c_str(), val, field._readOnly, setter );
        }

        void CenterNextWindow()
        {
            const ImGuiViewport* main_viewport = ImGui::GetMainViewport();
            const ImVec2 workPos = main_viewport->WorkPos;
            const ImVec2 workSize = main_viewport->WorkSize;
            const ImVec2 targetPos = workPos + ImVec2( workSize.x * 0.5f, workSize.y * 0.5f );

            ImGui::SetNextWindowPos( targetPos, ImGuiCond_Always, ImVec2( 0.5f, 0.5f ) );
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
