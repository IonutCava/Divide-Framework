// Copyright (c) 2026 DIVIDE-Studio

#include "Headers/ImageField.h"

#include "Core/Headers/PlatformContext.h"
#include "Editor/Headers/Utils.h"
#include "Platform/File/Headers/FileManagement.h"
#include "Platform/Headers/DisplayWindow.h"
#include "Utility/Headers/Localization.h"

#include <IconsForkAwesome.h>

namespace Divide
{
    namespace
    {
        constexpr F32 LABEL_WIDTH = 12.f; // In font sizes
    }

    bool DrawTextField( const char* label, const char* hint, string& text )
    {
        std::string edited{ text.c_str() };
        const bool  changed = Util::InputTextWithHint( label, hint, edited );
        if ( changed )
        {
            text = edited.c_str();
        }
        return changed;
    }

    void DrawFieldLabel( const char* label )
    {
        ImGui::AlignTextToFramePadding();
        ImGui::TextUnformatted( label );
        ImGui::SameLine( ImGui::GetFontSize() * LABEL_WIDTH );
        ImGui::SetNextItemWidth( -FLT_MIN );
    }

    void DrawProblem( const char* problem )
    {
        ImGui::PushStyleColor( ImGuiCol_Text, Util::ThemeColours::Current()._danger );
        ImGui::TextWrapped( "%s", problem != nullptr ? problem : "" );
        ImGui::PopStyleColor();
    }

    ImageFields::ImageFields( PlatformContext& context ) noexcept
        : _context( context )
    {
    }

    void ImageFields::draw( const char* hint, const FileDialogFilter& filter, const char* dialogTitle, const ResourcePath& startFolder, string& path )
    {
        const F32         clearWidth  = ImGui::GetFrameHeight();
        const ImGuiStyle& style       = ImGui::GetStyle();
        const char*       browseLabel = LOCALE_TEXT( "EDITOR_COMMON_BROWSE" );
        const F32         browseWidth = ImGui::CalcTextSize( browseLabel ).x + style.FramePadding.x * 2.f;
        ImGui::SetNextItemWidth( -( browseWidth + clearWidth + style.ItemSpacing.x * 2.f ) );
        DrawTextField( "##path", hint, path );
        ImGui::SameLine();
        ImGui::BeginDisabled( isDialogOpen() );
        const bool    browse = ImGui::Button( browseLabel );
        const ImGuiID id     = ImGui::GetItemID();
        ImGui::EndDisabled();
        ImGui::SameLine();
        ImGui::BeginDisabled( path.empty() );
        if ( ImGui::Button( ICON_FK_TIMES, ImVec2( clearWidth, 0.f ) ) )
        {
            path.clear();
        }
        ImGui::EndDisabled();
        ImGui::SetItemTooltip( "%s", LOCALE_TEXT( "EDITOR_COMMON_CLEAR" ) );

        if ( browse )
        {
            ResourcePath folder = _folder;
            if ( folder.empty() )
            {
                const FileError error = getAbsolutePath( startFolder, folder );
                DIVIDE_UNUSED( error );
            }
            _dialog.open( _context.mainWindow().getRawWindow(), dialogTitle, folder, { &filter, 1u } );
            _owner        = id;
            _dialogFailed = false;
        }
        if ( _owner != id )
        {
            return;
        }

        if ( const ResourcePath picked = _dialog.takeSelection(); !picked.empty() )
        {
            path    = picked.string();
            _folder = splitPathToNameAndLocation( picked )._path;
        }
        _dialogFailed = _dialog.takeFailure() || _dialogFailed;
        if ( _dialogFailed )
        {
            DrawProblem( LOCALE_TEXT( "EDITOR_COMMON_FILE_DIALOG_FAILED" ) );
        }
    }
}
