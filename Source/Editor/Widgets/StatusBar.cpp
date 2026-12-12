

#include "Headers/StatusBar.h"

#include "Core/Headers/PlatformContext.h"
#include "Editor/Headers/Editor.h"
#include "Editor/Headers/Utils.h"
#include "Platform/Video/Headers/GFXDevice.h"

#include <imgui_internal.h>

namespace Divide {

StatusBar::StatusBar(PlatformContext& context) noexcept
    : PlatformContextComponent(context)
{
}

void StatusBar::draw(const bool readOnly) const
{
    PROFILE_SCOPE_AUTO( Profiler::Category::GUI );

    ImGuiViewportP* viewport = (ImGuiViewportP*)(void*)ImGui::GetMainViewport();
    ImGuiWindowFlags window_flags = ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_MenuBar | ImGuiWindowFlags_NoDocking;

    if (readOnly)
    {
        ImGui::BeginDisabled();
    }

    if (ImGui::BeginViewportSideBar("##MainStatusBar", viewport, ImGuiDir_Down, ImGui::GetFrameHeight(), window_flags))
    {
        if (ImGui::BeginMenuBar())
        {
            if (!_messages.empty()) {
                const Message& frontMsg = _messages.front();
                if (!frontMsg._text.empty()) {
                    if (frontMsg._error) {
                        ImGui::PushStyleColor(ImGuiCol_Text, Util::ThemeColours::Current()._danger);
                    }

                    ImGui::TextUnformatted(frontMsg._text.c_str(), frontMsg._text.c_str() + frontMsg._text.length());

                    if (frontMsg._error) {
                        ImGui::PopStyleColor();
                    }
                }
            }

            const vec2<U16> renderRes = _context.gfx().renderingResolution();
            char resBuffer[32];
            const auto resResult = std::format_to_n(resBuffer, sizeof(resBuffer) - 1u, "Render: {}x{}", renderRes.width, renderRes.height);
            *resResult.out = '\0';
            const F32 resWidth = ImGui::CalcTextSize(resBuffer, resResult.out).x;
            const F32 availWidth = ImGui::GetContentRegionAvail().x;
            if (availWidth > resWidth)
            {
                ImGui::SetCursorPosX(ImGui::GetCursorPosX() + (availWidth - resWidth));
            }
            ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled));
            ImGui::TextUnformatted(resBuffer, resResult.out);
            ImGui::PopStyleColor();

            ImGui::EndMenuBar();
        }
        ImGui::End();
    }
    if (readOnly)
    {
        ImGui::EndDisabled();
    }
}

void StatusBar::update(const U64 deltaTimeUS) noexcept {
    if (_messages.empty()) {
        return;
    }
    
    Message& frontMsg = _messages.front();
    if (frontMsg._durationMS > 0.f) {
        frontMsg._durationMS -= Time::MicrosecondsToMilliseconds(deltaTimeUS);
        if (frontMsg._text.empty() || frontMsg._durationMS < 0.f) {
            _messages.pop();
        }
    }
}

void StatusBar::showMessage(const string& message, const F32 durationMS, const bool error) {
    _messages.push({message, durationMS, error});
}

} //namespace Divide
