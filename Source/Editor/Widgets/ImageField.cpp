// Copyright (c) 2026 DIVIDE-Studio

#include "Headers/ImageField.h"

#include "Platform/File/Headers/FileManagement.h"

#include <imgui_stdlib.h>

namespace Divide
{
    bool DrawTextField( const char* label, const char* hint, string& text )
    {
        std::string edited{ text.c_str() };
        const bool  changed = ImGui::InputTextWithHint( label, hint, &edited );
        if ( changed )
        {
            text = edited.c_str();
        }
        return changed;
    }

    void ImageFields::draw( const char* hint, const char* extensions, const char* dialogTitle, string& path )
    {
        const F32 buttonWidth = ImGui::CalcTextSize( "Browse..." ).x + ImGui::GetStyle().FramePadding.x * 2.f;
        ImGui::SetNextItemWidth( -( buttonWidth + ImGui::GetStyle().ItemSpacing.x ) );
        DrawTextField( "##path", hint, path );
        ImGui::SameLine();
        const bool    browse = ImGui::Button( "Browse..." );
        const ImGuiID id     = ImGui::GetItemID();
        if ( browse )
        {
            _dialog.emplace( false, true );
            _owner = id;
        }
        if ( !_dialog.has_value() || _owner != id )
        {
            return;
        }

        const string startFolder = _folder.empty() ? Paths::g_heightmapLocation.string() : _folder;
        const ImVec2 centre      = ImGui::GetMainViewport()->GetCenter();
        const ImVec2 size( ImGui::GetFontSize() * 45.f, ImGui::GetFontSize() * 35.f );
        const char* picked = _dialog->chooseFileDialog( browse,                                                          //dialogTriggerButton
                                                        startFolder.c_str(),                                             //directory
                                                        extensions,                                                      //fileFilterExtensionString
                                                        dialogTitle,                                                     //windowTitle
                                                        size,                                                            //windowSize
                                                        ImVec2( centre.x - size.x * 0.5f, centre.y - size.y * 0.5f ) ); //windowPos
        if ( picked[0] != '\0' )
        {
            path    = picked;
            _folder = splitPathToNameAndLocation( ResourcePath{ picked } )._path.string();
        }
        if ( picked[0] != '\0' || _dialog->hasUserJustCancelledDialog() )
        {
            _dialog.reset();
        }
    }
}
