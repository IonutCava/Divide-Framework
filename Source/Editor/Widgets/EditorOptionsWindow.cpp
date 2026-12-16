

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
            _sessionOpen = false;
            return;
        }

        PROFILE_SCOPE_AUTO( Profiler::Category::GUI );

        // Changes apply live but stay out of the global undo stack until Save, so Cancel restores the opening
        // values directly and never undoes unrelated editor edits
        if (!_sessionOpen)
        {
            _initialTheme = Attorney::EditorOptionsWindow::getTheme(_context.editor());
            _initialUIScalePercent = Attorney::EditorOptionsWindow::getUIScalePercent(_context.editor());
            _externalTextEditorPathDraft = Attorney::EditorOptionsWindow::externalTextEditorPath( _context.editor() ).string().c_str();
            _sessionOpen = true;
        }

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
        I32 selection = crtThemeIdx;
        if (ImGui::Combo("Editor Theme", &selection, EditorTheme::NAMES.data(), EditorTheme::COUNT))
        {
            Attorney::EditorOptionsWindow::setTheme(_context.editor(), selection);

        }

        const I32 currentScale = Attorney::EditorOptionsWindow::getUIScalePercent(_context.editor());
        const auto commitUIScale = [this, currentScale](const I32 newScale)
        {
            const I32 clamped = EditorUIScale::ClampPercent(newScale);
            if (clamped == currentScale)
            {
                return;
            }
            Attorney::EditorOptionsWindow::setUIScalePercent(_context.editor(), clamped);
        };

        char scalePreview[16]{};
        const auto [scaleEnd, _] = std::format_to_n(scalePreview, sizeof(scalePreview) - 1u, "{}%", currentScale);
        *scaleEnd = '\0';

        const ImGuiStyle& style = ImGui::GetStyle();
        ImGui::SetNextItemWidth(ImGui::CalcTextSize("200%").x + style.FramePadding.x * 2.f + ImGui::GetFrameHeight());
        if (ImGui::BeginCombo("UI scale", scalePreview, ImGuiComboFlags_HeightLarge))
        {
            for (size_t i = 0u; i < EditorUIScale::PRESETS.size(); ++i)
            {
                const bool selected = currentScale == EditorUIScale::PRESETS[i];
                if (ImGui::Selectable(EditorUIScale::PRESET_LABELS[i], selected))
                {
                    commitUIScale(EditorUIScale::PRESETS[i]);
                }
                if (selected)
                {
                    ImGui::SetItemDefaultFocus();
                }
            }
            ImGui::EndCombo();
        }
        ImGui::SetItemTooltip("UI scale");
        ImGui::SameLine();
        ImGui::BeginDisabled(currentScale == EditorUIScale::DEFAULT_PERCENT);
        if (ImGui::Button(ICON_FK_UNDO " Reset##UIScale"))
        {
            commitUIScale(EditorUIScale::DEFAULT_PERCENT);
        }
        ImGui::EndDisabled();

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
            Attorney::EditorOptionsWindow::setTheme(_context.editor(), _initialTheme);
            Attorney::EditorOptionsWindow::setUIScalePercent(_context.editor(), _initialUIScalePercent);
            _openDialog = false;
            _sessionOpen = false;
        }
        ImGui::SetItemDefaultFocus();
        ImGui::SameLine();
        if (Util::ConfirmButton(ICON_FK_FLOPPY_O" Save", ImVec2(120, 0)))
        {
            open = false;
            _openDialog = false;
            _sessionOpen = false;
            const auto registerChange = [this](const char* name, const I32 oldValue, const I32 newValue, const bool theme)
            {
                if (oldValue == newValue)
                {
                    return;
                }
                UndoEntry<I32> entry = {};
                entry._type = PushConstantType::INT;
                entry._name = name;
                entry._oldVal = oldValue;
                entry._newVal = newValue;
                entry._dataSetter = [this, theme](const I32& value)
                {
                    if (theme)
                    {
                        Attorney::EditorOptionsWindow::setTheme(_context.editor(), value);
                    }
                    else
                    {
                        Attorney::EditorOptionsWindow::setUIScalePercent(_context.editor(), value);
                    }
                };
                _context.editor().registerUndoEntry(entry);
            };
            registerChange("Theme Selection", _initialTheme, Attorney::EditorOptionsWindow::getTheme(_context.editor()), true);
            registerChange("UI Scale", _initialUIScalePercent, Attorney::EditorOptionsWindow::getUIScalePercent(_context.editor()), false);
            Attorney::EditorOptionsWindow::externalTextEditorPath( _context.editor(), ResourcePath{ _externalTextEditorPathDraft } );
            if (!_context.editor().saveToXML())
            {
                Attorney::EditorGeneralWidget::showStatusMessage(_context.editor(), "Save failed!", Time::SecondsToMilliseconds<F32>(3.0f), true);
            }
        }
        ImGui::SameLine();
        if (ImGui::Button("Defaults", ImVec2(120, 0)))
        {
            Attorney::EditorOptionsWindow::setTheme(_context.editor(), EditorTheme::SYSTEM);
            Attorney::EditorOptionsWindow::setUIScalePercent(_context.editor(), EditorUIScale::DEFAULT_PERCENT);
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
