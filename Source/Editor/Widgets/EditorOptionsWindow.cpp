

#include "Editor/Headers/Utils.h"

#include "Editor/Headers/Editor.h"
#include "Headers/EditorOptionsWindow.h"
#include "Core/Headers/PlatformContext.h"

#include <IconsForkAwesome.h>

namespace Divide {
    namespace
    {
        // In font sizes
        constexpr F32 WINDOW_WIDTH = 34.f;
        constexpr F32 LABEL_WIDTH = 8.f;
        constexpr F32 BUTTON_WIDTH = 7.f;

#if defined(IS_WINDOWS_BUILD)
        constexpr std::array PROGRAM_FILTERS = { FileDialogFilter{ "Programs", "exe" }, FileDialogFilter{ "All files", "*" } };
#else //IS_WINDOWS_BUILD
        constexpr std::array<FileDialogFilter, 0> PROGRAM_FILTERS{};
#endif //IS_WINDOWS_BUILD

        /// "Copy as path" adds quotes, and a completed macOS program folder ends in a slash
        [[nodiscard]] std::string_view CleanProgramPath( std::string_view path ) noexcept
        {
            path.remove_prefix( std::min( path.find_first_not_of( " \t\"" ), path.size() ) );
            path.remove_suffix( path.size() - ( path.find_last_not_of( " \t\"/\\" ) + 1u ) );
            return path;
        }

        void SettingLabel( const char* label )
        {
            ImGui::AlignTextToFramePadding();
            ImGui::TextUnformatted( label );
            ImGui::SameLine( ImGui::GetFontSize() * LABEL_WIDTH );
            ImGui::SetNextItemWidth( -(ImGui::GetFrameHeight() + ImGui::GetStyle().ItemSpacing.x) );
        }

        [[nodiscard]] bool ResetButton( const char* id, const bool isDefault )
        {
            ImGui::SameLine();
            ImGui::PushID( id );
            ImGui::BeginDisabled( isDefault );
            const bool pressed = ImGui::Button( ICON_FK_UNDO, ImVec2( ImGui::GetFrameHeight(), 0.f ) );
            ImGui::SetItemTooltip( "Back to the default" );
            ImGui::EndDisabled();
            ImGui::PopID();
            return pressed;
        }
    }

    EditorOptionsWindow::EditorOptionsWindow(PlatformContext& context)
        : PlatformContextComponent(context)
    {
    }

    void EditorOptionsWindow::update([[maybe_unused]] const U64 deltaTimeUS)
    {
    }

    void EditorOptionsWindow::draw(bool& open)
    {
        if (!open) {
            _sessionOpen = false;
            return;
        }

        PROFILE_SCOPE_AUTO( Profiler::Category::GUI );

        if (!_sessionOpen)
        {
            _initialTheme = Attorney::EditorOptionsWindow::getTheme(_context.editor());
            _initialUIScalePercent = Attorney::EditorOptionsWindow::getUIScalePercent(_context.editor());
            _initialGridAxisWidth = _context.editor().infiniteGridAxisWidth();
            _initialGridScale = _context.editor().infiniteGridScale();
            _initialGizmoThickness = _context.editor().gizmoThickness();
            _externalTextEditorPathDraft = Attorney::EditorOptionsWindow::externalTextEditorPath( _context.editor() ).string().c_str();
            const string defaultTextEditor = DefaultTextEditorName();
            _defaultTextEditorLabel = defaultTextEditor.empty() ? "System default" : std::format( "{} (system default)", defaultTextEditor.c_str() );
            _sessionOpen = true;
        }

        if ( const ResourcePath textEditor = _textEditorDialog.takeSelection(); !textEditor.empty() )
        {
            _externalTextEditorPathDraft = textEditor.string().c_str();
        }
        if ( _textEditorDialog.takeFailure() )
        {
            Attorney::EditorGeneralWidget::showStatusMessage( _context.editor(), "The system's file dialog can't open. Type the path instead", Time::SecondsToMilliseconds<F32>( 5.0f ), true );
        }

        constexpr ImGuiWindowFlags flags = ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoDocking;

        Util::CenterNextWindow( ImGuiCond_Appearing );
        ImGui::SetNextWindowSize( ImVec2( ImGui::GetFontSize() * WINDOW_WIDTH, 0.f ) );
        if (ImGui::Begin("Editor options", nullptr, flags))
        {
            ImGui::BeginDisabled( _textEditorDialog.isOpen() );
            drawAppearance();
            drawGrid();
            drawGizmo();
            drawExternalTools();
            drawButtons( open );
            ImGui::EndDisabled();
        }
        ImGui::End();
    }

    void EditorOptionsWindow::drawAppearance()
    {
        Editor& editor = _context.editor();

        ImGui::SeparatorText( "Appearance" );

        SettingLabel( "Theme" );
        I32 theme = Attorney::EditorOptionsWindow::getTheme( editor );
        if ( Util::Combo( "##Theme", &theme, EditorTheme::NAMES.data(), EditorTheme::COUNT ) )
        {
            Attorney::EditorOptionsWindow::setTheme( editor, theme );
        }
        if ( ResetButton( "Theme", theme == EditorTheme::SYSTEM ) )
        {
            Attorney::EditorOptionsWindow::setTheme( editor, EditorTheme::SYSTEM );
        }

        SettingLabel( "UI scale" );
        const I32 currentScale = Attorney::EditorOptionsWindow::getUIScalePercent( editor );
        char scalePreview[16]{};
        const auto [scaleEnd, _] = std::format_to_n( scalePreview, sizeof( scalePreview ) - 1u, "{}%", currentScale );
        *scaleEnd = '\0';
        if ( Util::BeginCombo( "##UIScale", scalePreview, ImGuiComboFlags_HeightLarge ) )
        {
            for ( size_t i = 0u; i < EditorUIScale::PRESETS.size(); ++i )
            {
                const bool selected = currentScale == EditorUIScale::PRESETS[i];
                if ( ImGui::Selectable( EditorUIScale::PRESET_LABELS[i], selected ) )
                {
                    Attorney::EditorOptionsWindow::setUIScalePercent( editor, EditorUIScale::PRESETS[i] );
                }
                if ( selected )
                {
                    ImGui::SetItemDefaultFocus();
                }
            }
            ImGui::EndCombo();
        }
        if ( ResetButton( "UIScale", currentScale == EditorUIScale::DEFAULT_PERCENT ) )
        {
            Attorney::EditorOptionsWindow::setUIScalePercent( editor, EditorUIScale::DEFAULT_PERCENT );
        }
    }

    void EditorOptionsWindow::drawGrid()
    {
        Editor& editor = _context.editor();

        ImGui::SeparatorText( "Grid" );

        SettingLabel( "Line spacing" );
        F32 lineSpacing = 1.f / editor.infiniteGridScale();
        if ( Util::SliderFloat( "##LineSpacing",                                                //label
                                &lineSpacing,                                                   //value
                                Config::Editor::GRID_MIN_LINE_SPACING,                          //min
                                Config::Editor::GRID_MAX_LINE_SPACING,                          //max
                                "%.2f m",                                                       //format
                                ImGuiSliderFlags_Logarithmic | ImGuiSliderFlags_AlwaysClamp ) ) //flags
        {
            editor.infiniteGridScale( 1.f / lineSpacing );
        }
        if ( ResetButton( "LineSpacing", COMPARE( editor.infiniteGridScale(), Config::Editor::GRID_SCALE ) ) )
        {
            editor.infiniteGridScale( Config::Editor::GRID_SCALE );
        }

        SettingLabel( "Axis width" );
        F32 axisWidth = editor.infiniteGridAxisWidth() * 2.f;
        if ( Util::SliderFloat( "##AxisWidth",                             //label
                                &axisWidth,                                //value
                                Config::Editor::GRID_MIN_AXIS_WIDTH * 2.f, //min
                                Config::Editor::GRID_MAX_AXIS_WIDTH * 2.f, //max
                                "%.1f px",                                 //format
                                ImGuiSliderFlags_AlwaysClamp ) )           //flags
        {
            editor.infiniteGridAxisWidth( axisWidth * 0.5f );
        }
        if ( ResetButton( "AxisWidth", COMPARE( editor.infiniteGridAxisWidth(), Config::Editor::GRID_AXIS_WIDTH ) ) )
        {
            editor.infiniteGridAxisWidth( Config::Editor::GRID_AXIS_WIDTH );
        }
    }

    void EditorOptionsWindow::drawGizmo()
    {
        Editor& editor = _context.editor();

        ImGui::SeparatorText( "Gizmo" );

        SettingLabel( "Thickness" );
        F32 thickness = editor.gizmoThickness();
        if ( Util::SliderFloat( "##GizmoThickness",                  //label
                                &thickness,                          //value
                                Config::Editor::GIZMO_MIN_THICKNESS, //min
                                Config::Editor::GIZMO_MAX_THICKNESS, //max
                                "%.1fx",                             //format
                                ImGuiSliderFlags_AlwaysClamp ) )     //flags
        {
            editor.gizmoThickness( thickness );
        }
        ImGui::SetItemTooltip( "Width of the move, rotate and scale handles, and of the area you can click" );
        if ( ResetButton( "GizmoThickness", COMPARE( editor.gizmoThickness(), Config::Editor::GIZMO_THICKNESS ) ) )
        {
            editor.gizmoThickness( Config::Editor::GIZMO_THICKNESS );
        }
    }

    void EditorOptionsWindow::drawExternalTools()
    {
        ImGui::SeparatorText( "External tools" );

        SettingLabel( "Text editor" );
        const ImGuiStyle& style = ImGui::GetStyle();
        const F32 browseWidth = ImGui::CalcTextSize( "Browse..." ).x + style.FramePadding.x * 2.f;
        ImGui::SetNextItemWidth( -(browseWidth + ImGui::GetFrameHeight() + style.ItemSpacing.x * 2.f) );

        Util::InputTextWithHint( "##TextEditor", _defaultTextEditorLabel.c_str(), _externalTextEditorPathDraft );
        const bool useDefault = _externalTextEditorPathDraft.empty();
        ImGui::SetItemTooltip( "Opens shaders and other source files: %s", ( useDefault ? _defaultTextEditorLabel : _externalTextEditorPathDraft ).c_str() );

        ImGui::SameLine();
        if ( ImGui::Button( "Browse..." ) )
        {
            _textEditorDialog.open( _context.mainWindow().getRawWindow(),         //parent
                                    "Choose text editor",                         //title
                                    ResourcePath{ _externalTextEditorPathDraft }, //startLocation
                                    PROGRAM_FILTERS );                            //filters
        }
        if ( ResetButton( "TextEditor", useDefault ) )
        {
            _externalTextEditorPathDraft.clear();
        }
    }

    void EditorOptionsWindow::drawButtons( bool& open )
    {
        Editor& editor = _context.editor();

        ImGui::Spacing();
        ImGui::Separator();
        ImGui::Spacing();

        const ImVec2 buttonSize( ImGui::GetFontSize() * BUTTON_WIDTH, 0.f );
        if ( ImGui::Button( "Defaults", buttonSize ) )
        {
            Attorney::EditorOptionsWindow::setTheme( editor, EditorTheme::SYSTEM );
            Attorney::EditorOptionsWindow::setUIScalePercent( editor, EditorUIScale::DEFAULT_PERCENT );
            editor.infiniteGridAxisWidth( Config::Editor::GRID_AXIS_WIDTH );
            editor.infiniteGridScale( Config::Editor::GRID_SCALE );
            editor.gizmoThickness( Config::Editor::GIZMO_THICKNESS );
            _externalTextEditorPathDraft.clear();
        }

        ImGui::SameLine( ImGui::GetWindowWidth() - ImGui::GetStyle().WindowPadding.x - ImGui::GetStyle().ItemSpacing.x - buttonSize.x * 2.f );
        if ( Util::CancelButton( "Cancel", buttonSize ) || (!_textEditorDialog.isOpen() && ImGui::Shortcut( ImGuiKey_Escape )) )
        {
            open = false;
            Attorney::EditorOptionsWindow::setTheme( editor, _initialTheme );
            Attorney::EditorOptionsWindow::setUIScalePercent( editor, _initialUIScalePercent );
            editor.infiniteGridAxisWidth( _initialGridAxisWidth );
            editor.infiniteGridScale( _initialGridScale );
            editor.gizmoThickness( _initialGizmoThickness );
        }

        ImGui::SameLine();
        const bool enterPressed = !_textEditorDialog.isOpen() && !ImGui::GetIO().NavVisible && (ImGui::Shortcut( ImGuiKey_Enter ) || ImGui::Shortcut( ImGuiKey_KeypadEnter ));
        const bool save = Util::ConfirmButton( ICON_FK_FLOPPY_O " Save", buttonSize ) || enterPressed;
        ImGui::SetItemDefaultFocus();
        if ( save )
        {
            open = false;
            Attorney::EditorOptionsWindow::externalTextEditorPath( editor, ResourcePath{ CleanProgramPath( _externalTextEditorPathDraft ) } );
            if ( !editor.saveToXML() )
            {
                Attorney::EditorGeneralWidget::showStatusMessage( editor, "Save failed!", Time::SecondsToMilliseconds<F32>( 3.0f ), true );
            }
        }
    }

} //namespace Divide
