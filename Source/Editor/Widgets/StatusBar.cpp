

#include "Headers/StatusBar.h"

#include "Core/Headers/PlatformContext.h"
#include "Editor/Headers/Editor.h"
#include "Editor/Headers/Utils.h"
#include "Platform/Video/Headers/GFXDevice.h"
#include "Utility/Headers/Localization.h"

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
            if ( _count > 0u )
            {
                const Message& frontMsg = _messages[_head];
                if ( frontMsg._length > 0u )
                {
                    if (frontMsg._error) {
                        ImGui::PushStyleColor(ImGuiCol_Text, Util::ThemeColours::Current()._danger);
                    }

                    ImGui::TextUnformatted( frontMsg._text.data(), frontMsg._text.data() + frontMsg._length );

                    if (frontMsg._error) {
                        ImGui::PopStyleColor();
                    }
                }
            }

            const vec2<U16> renderRes = _context.gfx().renderingResolution();
            Str<64> resBuffer;
            Util::StringFormatTo( resBuffer, LOCALE_TEXT( "EDITOR_STATUS_RENDER_RES" ), renderRes.width, renderRes.height );
            const F32 resWidth = ImGui::CalcTextSize( resBuffer.c_str(), resBuffer.c_str() + resBuffer.size() ).x;
            const F32 availWidth = ImGui::GetContentRegionAvail().x;
            if (availWidth > resWidth)
            {
                ImGui::SetCursorPosX(ImGui::GetCursorPosX() + (availWidth - resWidth));
            }
            ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled));
            ImGui::TextUnformatted( resBuffer.c_str(), resBuffer.c_str() + resBuffer.size() );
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
    if ( _count == 0u )
    {
        return;
    }

    Message& frontMsg = _messages[_head];
    if (frontMsg._durationMS > 0.f) {
        frontMsg._durationMS -= Time::MicrosecondsToMilliseconds(deltaTimeUS);
        if ( frontMsg._length == 0u || frontMsg._durationMS <= 0.f )
        {
            _head = to_U8( ( _head + 1u ) % MAX_QUEUED_MESSAGES );
            --_count;
        }
    }
}

void StatusBar::showMessage( const std::string_view message, const F32 durationMS, const bool error ) noexcept
{
    if ( _count == MAX_QUEUED_MESSAGES )
    {
        _head = to_U8( ( _head + 1u ) % MAX_QUEUED_MESSAGES );
        --_count;
    }

    const U8     tail    = to_U8( ( _head + _count ) % MAX_QUEUED_MESSAGES );
    Message&     slot    = _messages[tail];
    const size_t copyLen = std::min( message.size(), MAX_MESSAGE_LENGTH );
    if ( copyLen > 0u )
    {
        std::memcpy( slot._text.data(), message.data(), copyLen );
    }
    slot._text[copyLen] = '\0';
    slot._length        = to_U16( copyLen );
    slot._durationMS    = durationMS;
    slot._error         = error;
    ++_count;
}

} //namespace Divide
