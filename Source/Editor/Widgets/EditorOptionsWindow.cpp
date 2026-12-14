

#include "Editor/Headers/UndoManager.h"
#include "Editor/Headers/Utils.h"

#include "Editor/Headers/Editor.h"
#include "Headers/EditorOptionsWindow.h"
#include "Core/Headers/PlatformContext.h"

#include <IconsForkAwesome.h>

#include <imgui_stdlib.h>

namespace Divide {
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
            _wasOpen = false;
            return;
        }

        if (!_wasOpen)
        {
            _externalTextEditorPathDraft = Attorney::EditorOptionsWindow::externalTextEditorPath( _context.editor() ).string().c_str();
            _wasOpen = true;
        }

        PROFILE_SCOPE_AUTO( Profiler::Category::GUI );

        const U32 flags = ImGuiWindowFlags_NoResize |
                          ImGuiWindowFlags_NoCollapse |
                          ImGuiWindowFlags_AlwaysAutoResize |
                          ImGuiWindowFlags_NoDocking |
                          (_openDialog ? ImGuiWindowFlags_NoBringToFrontOnFocus : ImGuiWindowFlags_Tooltip);

        Util::CenterNextWindow();
        if (!ImGui::Begin("Editor options", nullptr, flags))
        {
            ImGui::End();
            return;
        }
        
        F32 axisWidth = _context.editor().infiniteGridAxisWidth();
        ImGui::Text(ICON_FK_PLUS_SQUARE_O);
        ImGui::SameLine();
        if (ImGui::SliderFloat("Grid axis width", &axisWidth, 0.01f, 10.0f, "%.3f"))
        {
            _context.editor().infiniteGridAxisWidth(axisWidth);
        }

        ImGui::SameLine();
        F32 gridLineWidth = 10.1f - _context.editor().infiniteGridScale();
        if (ImGui::SliderFloat("Grid scale", &gridLineWidth, 1.f, 10.f, "%.3f"))
        {
            _context.editor().infiniteGridScale(10.1f - gridLineWidth);
        }

        const I32 crtThemeIdx = Attorney::EditorOptionsWindow::getTheme(_context.editor());
        const auto changeTheme = [this, crtThemeIdx](const I32 newTheme)
        {
            if (newTheme == crtThemeIdx)
            {
                return;
            }

            Attorney::EditorOptionsWindow::setTheme(_context.editor(), newTheme);

            UndoEntry<I32> undo = {};
            undo._type = PushConstantType::INT;
            undo._name = "Theme Selection";
            undo._oldVal = crtThemeIdx;
            undo._newVal = newTheme;
            undo._dataSetter = [this](const I32& data)
            {
                Attorney::EditorOptionsWindow::setTheme(_context.editor(), data);
            };
            _context.editor().registerUndoEntry(undo);
            ++_changeCount;
        };

        I32 selection = crtThemeIdx;
        if (ImGui::Combo("Editor Theme", &selection, EditorTheme::NAMES.data(), EditorTheme::COUNT))
        {
            changeTheme(selection);
        }

        ImGui::Separator();

        ImGui::Text( "Text Editor:" ); ImGui::SameLine();
        if (ImGui::InputText("##Text Editor:", &_externalTextEditorPathDraft, ImGuiInputTextFlags_ReadOnly))
        {
        }

        ImGui::SameLine();
        const bool openDialog = ImGui::Button("Select");
        if (openDialog)
        {
            ImGuiFs::Dialog::WindowLTRBOffsets.x = 20;
            ImGuiFs::Dialog::WindowLTRBOffsets.y = 20;
            _openDialog = true;
        }
        ImGui::Separator();

        ImGui::Separator();
        if (Util::CancelButton("Cancel", ImVec2(120, 0)))
        {
            open = false;
            _openDialog = false;
            _wasOpen = false;
            _externalTextEditorPathDraft = Attorney::EditorOptionsWindow::externalTextEditorPath( _context.editor() ).string().c_str();
            DIVIDE_ASSERT(_changeCount <= _context.editor().UndoStackSize());
            for (U16 i = 0; i < _changeCount; ++i)
            {
                if (!_context.editor().Undo())
                {
                    NOP();
                }
            }
            _changeCount = 0u;
        }
        ImGui::SetItemDefaultFocus();
        ImGui::SameLine();
        if (Util::ConfirmButton(ICON_FK_FLOPPY_O" Save", ImVec2(120, 0)))
        {
            open = false;
            _openDialog = false;
            _wasOpen = false;
            _changeCount = 0u;
            Attorney::EditorOptionsWindow::externalTextEditorPath( _context.editor(), ResourcePath{ _externalTextEditorPathDraft } );
            if (!_context.editor().saveToXML())
            {
                Attorney::EditorGeneralWidget::showStatusMessage(_context.editor(), "Save failed!", Time::SecondsToMilliseconds<F32>(3.0f), true);
            }
        }
        ImGui::SameLine();
        if (ImGui::Button("Defaults", ImVec2(120, 0)))
        {
            changeTheme(EditorTheme::SYSTEM);
        }
        ImGui::End();

        if (_openDialog)
        {
            Util::CenterNextWindow();
            const char* selectedPath = _fileOpenDialog.chooseFileDialog(openDialog, nullptr, nullptr, "Choose text editor", ImVec2(-1, -1), ImGui::GetMainViewport()->WorkPos);
            if (selectedPath != nullptr && selectedPath[0] != '\0')
            {
                _externalTextEditorPathDraft = selectedPath;
                _openDialog = false;
            }

            if (_fileOpenDialog.hasUserJustCancelledDialog())
            {
                _openDialog = false;
            }
        }
    }

} //namespace Divide
