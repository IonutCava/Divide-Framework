// Copyright (c) 2026 DIVIDE-Studio

#include "Headers/GroundMaterialWidget.h"

#include "Core/Headers/PlatformContext.h"
#include "Editor/Headers/NodeCreator.h"
#include "Editor/Headers/Utils.h"
#include "Editor/Widgets/Headers/ImGuiExtensions.h"
#include "Platform/File/Headers/FileManagement.h"
#include "Utility/Headers/Localization.h"

namespace Divide
{
    struct GroundMaterialWidget::Job
    {
        GroundMaterialSettings _settings;
        string                 _error;
        std::atomic_bool       _done{ false };
    };

    GroundMaterialWidget::GroundMaterialWidget( PlatformContext& context ) noexcept
        : _context( context )
        , _images( context )
    {
    }

    void GroundMaterialWidget::openDialog()
    {
        _settings       = {};
        _settings._name = UniqueNodeName( "Ground", []( const std::string_view name ) { return GroundMaterialNameProblem( name ) != nullptr; } ).c_str();
        _images.forgetDialog();
        _job.reset();
        _nameProblem     = nullptr;
        _dialogRequested = true;
        _isOpen          = true;
    }

    std::optional<string> GroundMaterialWidget::drawDialog()
    {
        const Str<256> title = ImGui::LocalisedLabel( LOCALE_TEXT( "EDITOR_GROUND_NEW_TITLE" ), "New Ground Material" );
        if ( std::exchange( _dialogRequested, false ) )
        {
            ImGui::OpenPopup( title.c_str() );
        }

        const F32 fontSize = ImGui::GetFontSize();
        ImGui::SetNextWindowPos( ImGui::GetMainViewport()->GetCenter(), ImGuiCond_Appearing, ImVec2( 0.5f, 0.5f ) );
        ImGui::SetNextWindowSize( ImVec2( fontSize * 40.f, 0.f ), ImGuiCond_Appearing );
        _isOpen = ImGui::BeginPopupModal( title.c_str() );
        if ( !_isOpen )
        {
            return std::nullopt;
        }

        const bool            isWriting = _job != nullptr && !_job->_done.load( std::memory_order_acquire );
        std::optional<string> created;
        if ( _job != nullptr && !isWriting && _job->_error.empty() )
        {
            created = _job->_settings._name;
            _job.reset();
        }

        ImGui::BeginDisabled( isWriting );
        drawSettings();

        const char* problem = _nameProblem != nullptr ? _nameProblem : GroundMaterialProblem( _settings );
        const char* error   = _job != nullptr && !isWriting && _job->_settings == _settings ? _job->_error.c_str() : "";
        const bool  cancelled = Util::CancelButton( LOCALE_TEXT( "EDITOR_COMMON_CANCEL" ), ImVec2( fontSize * 8.f, 0.f ) ) || ( !isWriting && !_images.isDialogOpen() && ImGui::Shortcut( ImGuiKey_Escape ) );
        ImGui::SameLine();
        ImGui::BeginDisabled( problem != nullptr );
        const bool confirmed = Util::ConfirmButton( LOCALE_TEXT( "EDITOR_COMMON_CREATE" ), ImVec2( fontSize * 8.f, 0.f ) );
        ImGui::EndDisabled();
        ImGui::EndDisabled();
        if ( isWriting )
        {
            ImGui::TextUnformatted( LOCALE_TEXT( "EDITOR_GROUND_WRITING" ) );
        }
        else
        {
            DrawProblem( problem != nullptr ? problem : error );
        }

        if ( confirmed )
        {
            _job            = std::make_shared<Job>();
            _job->_settings = _settings;
            _context.taskPool( TaskPoolType::LOW_PRIORITY ).enqueue( *CreateTask( [job = _job]( const Task& )
            {
                const bool written = WriteGroundMaterial( job->_settings, GroundMaterialFolders( job->_settings._name ), job->_error );
                DIVIDE_UNUSED( written );
                job->_done.store( true, std::memory_order_release );
            } ) );
        }
        if ( cancelled || created.has_value() )
        {
            ImGui::CloseCurrentPopup();
            _isOpen = false;
        }
        ImGui::EndPopup();
        return created;
    }

    void GroundMaterialWidget::drawSettings()
    {
        DrawFieldLabel( LOCALE_TEXT( "EDITOR_COMMON_NAME" ) );
        if ( DrawTextField( "##Name", "", _settings._name ) )
        {
            _nameProblem = GroundMaterialNameProblem( _settings._name );
        }

        ImGui::SeparatorText( LOCALE_TEXT( "EDITOR_TERRAIN_FILTER_IMAGES" ) );
        drawImage( LOCALE_TEXT( "EDITOR_GROUND_COLOUR" ), LOCALE_TEXT( "EDITOR_GROUND_COLOUR_HINT" ), _settings._colourFile );
        drawImage( LOCALE_TEXT( "EDITOR_GROUND_ROUGHNESS" ), LOCALE_TEXT( "EDITOR_GROUND_ROUGHNESS_HINT" ), _settings._roughnessFile );
        drawImage( LOCALE_TEXT( "EDITOR_GROUND_NORMAL" ), LOCALE_TEXT( "EDITOR_GROUND_NORMAL_HINT" ), _settings._normalFile );
        drawImage( LOCALE_TEXT( "EDITOR_GROUND_HEIGHT" ), LOCALE_TEXT( "EDITOR_GROUND_HEIGHT_HINT" ), _settings._heightFile );

        ImGui::Spacing();
        ImGui::BeginDisabled( !_settings._roughnessFile.empty() );
        DrawFieldLabel( LOCALE_TEXT( "EDITOR_GROUND_ROUGHNESS_VALUE" ) );
        Util::SliderFloat( "##Roughness", &_settings._roughness, 0.f, 1.f, "%.2f" );
        ImGui::EndDisabled();
        ImGui::BeginDisabled( _settings._normalFile.empty() );
        ImGui::Checkbox( LOCALE_TEXT( "EDITOR_GROUND_GREEN_DOWN" ), &_settings._isGreenDown );
        ImGui::EndDisabled();
        ImGui::TextWrapped( "%s", LOCALE_TEXT( "EDITOR_GROUND_HINT" ) );
    }

    void GroundMaterialWidget::drawImage( const char* label, const char* hint, string& path )
    {
        ImGui::PushID( &path );
        DrawFieldLabel( label );
        _images.draw( hint,
                      { LOCALE_TEXT( "EDITOR_TERRAIN_FILTER_IMAGES" ), "png;jpg;tga" },
                      LOCALE_TEXT( "EDITOR_GROUND_PICK_IMAGE" ),
                      Paths::g_texturesLocation,
                      path );
        ImGui::PopID();
    }
}
