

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
        constexpr F32 FILE_DIALOG_WIDTH = 45.f;
        constexpr F32 FILE_DIALOG_HEIGHT = 35.f;

        constexpr const char* WINDOW_NAME = "Editor options";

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
        : PlatformContextComponent(context),
          _fileOpenDialog(false, true)
    {
    }

    void EditorOptionsWindow::update([[maybe_unused]] const U64 deltaTimeUS)
    {
    }

    void EditorOptionsWindow::draw(bool& open)
    {
        if (!open) {
            _openDialog = false;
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

        const U32 flags = ImGuiWindowFlags_NoResize |
                          ImGuiWindowFlags_NoCollapse |
                          ImGuiWindowFlags_NoDocking |
                          (_openDialog ? ImGuiWindowFlags_NoBringToFrontOnFocus : ImGuiWindowFlags_None);

        Util::CenterNextWindow( ImGuiCond_Appearing );
        ImGui::SetNextWindowSize( ImVec2( ImGui::GetFontSize() * WINDOW_WIDTH, 0.f ) );
        if (!ImGui::Begin(WINDOW_NAME, nullptr, flags))
        {
            ImGui::End();
            return;
        }

        drawAppearance();
        drawGrid();
        drawGizmo();
        const bool openDialog = drawExternalTools();
        drawButtons( open );
        ImGui::End();

        if (openDialog)
        {
            ImGuiFs::Dialog::WindowLTRBOffsets.x = 20;
            ImGuiFs::Dialog::WindowLTRBOffsets.y = 20;
            _openDialog = true;
        }

        if (_openDialog)
        {
            const ImVec2 centre = ImGui::GetMainViewport()->GetCenter();
            const ImVec2 size( ImGui::GetFontSize() * FILE_DIALOG_WIDTH, ImGui::GetFontSize() * FILE_DIALOG_HEIGHT );
            const char* selectedPath = _fileOpenDialog.chooseFileDialog( openDialog,                                                     //dialogTriggerButton
                                                                         nullptr,                                                        //directory
                                                                         nullptr,                                                        //fileFilterExtensionString
                                                                         "Choose text editor",                                           //windowTitle
                                                                         size,                                                           //windowSize
                                                                         ImVec2( centre.x - size.x * 0.5f, centre.y - size.y * 0.5f ) ); //windowPos
            if (selectedPath != nullptr && selectedPath[0] != '\0')
            {
                _externalTextEditorPathDraft = selectedPath;
                _openDialog = false;
            }

            if (_fileOpenDialog.hasUserJustCancelledDialog())
            {
                _openDialog = false;
            }

            if (!_openDialog)
            {
                ImGui::SetWindowFocus(WINDOW_NAME);
            }
        }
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

    bool EditorOptionsWindow::drawExternalTools()
    {
        ImGui::SeparatorText( "External tools" );

        SettingLabel( "Text editor" );
        const ImGuiStyle& style = ImGui::GetStyle();
        const F32 browseWidth = ImGui::CalcTextSize( "Browse..." ).x + style.FramePadding.x * 2.f;
        ImGui::SetNextItemWidth( -(browseWidth + ImGui::GetFrameHeight() + style.ItemSpacing.x * 2.f) );

        const bool useDefault = _externalTextEditorPathDraft.empty();
        std::string& text = useDefault ? _defaultTextEditorLabel : _externalTextEditorPathDraft;
        ImGui::PushStyleColor( ImGuiCol_Text, ImGui::GetStyleColorVec4( useDefault ? ImGuiCol_TextDisabled : ImGuiCol_Text ) );
        Util::InputText( "##TextEditor", text.data(), text.size() + 1u, ImGuiInputTextFlags_ReadOnly );
        ImGui::PopStyleColor();
        ImGui::SetItemTooltip( "Opens shaders and other source files: %s", text.c_str() );

        ImGui::SameLine();
        const bool browse = ImGui::Button( "Browse..." );
        if ( ResetButton( "TextEditor", useDefault ) )
        {
            _externalTextEditorPathDraft.clear();
        }
        return browse;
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
        if ( Util::CancelButton( "Cancel", buttonSize ) || (!_openDialog && ImGui::Shortcut( ImGuiKey_Escape )) )
        {
            open = false;
            Attorney::EditorOptionsWindow::setTheme( editor, _initialTheme );
            Attorney::EditorOptionsWindow::setUIScalePercent( editor, _initialUIScalePercent );
            editor.infiniteGridAxisWidth( _initialGridAxisWidth );
            editor.infiniteGridScale( _initialGridScale );
            editor.gizmoThickness( _initialGizmoThickness );
        }

        ImGui::SameLine();
        const bool enterPressed = !_openDialog && !ImGui::GetIO().NavVisible && (ImGui::Shortcut( ImGuiKey_Enter ) || ImGui::Shortcut( ImGuiKey_KeypadEnter ));
        const bool save = Util::ConfirmButton( ICON_FK_FLOPPY_O " Save", buttonSize ) || enterPressed;
        ImGui::SetItemDefaultFocus();
        if ( save )
        {
            open = false;
            Attorney::EditorOptionsWindow::externalTextEditorPath( editor, ResourcePath{ _externalTextEditorPathDraft } );
            if ( !editor.saveToXML() )
            {
                Attorney::EditorGeneralWidget::showStatusMessage( editor, "Save failed!", Time::SecondsToMilliseconds<F32>( 3.0f ), true );
            }
        }
    }

} //namespace Divide
