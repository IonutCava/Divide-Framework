// Copyright (c) 2026 DIVIDE-Studio

#include "Headers/GroundMaterialWidget.h"

#include "Core/Headers/TaskPool.h"
#include "Editor/Headers/NodeCreator.h"
#include "Editor/Headers/Utils.h"

namespace Divide
{
    namespace
    {
        constexpr const char* DIALOG_NAME = "New Ground Material";
    }

    struct GroundMaterialWidget::Job
    {
        GroundMaterialSettings _settings;
        string                 _error;
        std::atomic_bool       _done{ false };
    };

    GroundMaterialWidget::GroundMaterialWidget( TaskPool& taskPool ) noexcept
        : _taskPool( taskPool )
    {
    }

    void GroundMaterialWidget::openDialog()
    {
        _settings       = {};
        _settings._name = UniqueNodeName( "Ground", []( const std::string_view name ) { return GroundMaterialNameProblem( name ) != nullptr; } ).c_str();
        _images.closeDialog();
        _job.reset();
        _nameProblem     = nullptr;
        _dialogRequested = true;
    }

    std::optional<string> GroundMaterialWidget::drawDialog()
    {
        if ( std::exchange( _dialogRequested, false ) )
        {
            ImGui::OpenPopup( DIALOG_NAME );
        }

        const F32 fontSize = ImGui::GetFontSize();
        ImGui::SetNextWindowPos( ImGui::GetMainViewport()->GetCenter(), ImGuiCond_Appearing, ImVec2( 0.5f, 0.5f ) );
        ImGui::SetNextWindowSize( ImVec2( fontSize * 40.f, 0.f ), ImGuiCond_Appearing );
        if ( !ImGui::BeginPopupModal( DIALOG_NAME ) )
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
        if ( isWriting )
        {
            ImGui::TextUnformatted( "Writing the images..." );
        }
        else
        {
            ImGui::PushStyleColor( ImGuiCol_Text, Util::ThemeColours::Current()._danger );
            ImGui::TextWrapped( "%s", problem != nullptr ? problem : error );
            ImGui::PopStyleColor();
        }

        const bool cancelled = Util::CancelButton( "Cancel", ImVec2( fontSize * 8.f, 0.f ) );
        ImGui::SameLine();
        ImGui::BeginDisabled( problem != nullptr );
        const bool confirmed = Util::ConfirmButton( "Create", ImVec2( fontSize * 8.f, 0.f ) );
        ImGui::EndDisabled();
        ImGui::EndDisabled();

        if ( confirmed )
        {
            _job            = std::make_shared<Job>();
            _job->_settings = _settings;
            _taskPool.enqueue( *CreateTask( [job = _job]( const Task& )
            {
                const bool written = WriteGroundMaterial( job->_settings, GroundMaterialFolders( job->_settings._name ), job->_error );
                DIVIDE_UNUSED( written );
                job->_done.store( true, std::memory_order_release );
            } ) );
        }
        if ( cancelled || created.has_value() )
        {
            ImGui::CloseCurrentPopup();
        }
        ImGui::EndPopup();
        return created;
    }

    void GroundMaterialWidget::drawSettings()
    {
        if ( DrawTextField( "Name", "", _settings._name ) )
        {
            _nameProblem = GroundMaterialNameProblem( _settings._name );
        }

        ImGui::SeparatorText( "Images" );
        if ( ImGui::BeginTable( "Images", 2, ImGuiTableFlags_SizingStretchProp ) )
        {
            ImGui::TableSetupColumn( "Use", ImGuiTableColumnFlags_WidthFixed );
            ImGui::TableSetupColumn( "File", ImGuiTableColumnFlags_WidthStretch );
            drawImage( "Colour", "Needed", _settings._colourFile );
            drawImage( "Roughness", "No image: the value below everywhere", _settings._roughnessFile );
            drawImage( "Normal", "No image: a smooth surface", _settings._normalFile );
            drawImage( "Height", "No image: a flat surface", _settings._heightFile );
            ImGui::EndTable();
        }

        ImGui::BeginDisabled( !_settings._roughnessFile.empty() );
        ImGui::SliderFloat( "Roughness", &_settings._roughness, 0.f, 1.f, "%.2f" );
        ImGui::EndDisabled();
        ImGui::BeginDisabled( _settings._normalFile.empty() );
        ImGui::Checkbox( "Green points down in the normal image (DirectX style)", &_settings._isGreenDown );
        ImGui::EndDisabled();
        ImGui::TextWrapped( "Use square images that repeat without a seam. They are copied to Assets/Terrain in three sizes, for every scene to use." );
    }

    void GroundMaterialWidget::drawImage( const char* label, const char* hint, string& path )
    {
        ImGui::PushID( label );
        ImGui::TableNextColumn();
        ImGui::AlignTextToFramePadding();
        ImGui::TextUnformatted( label );
        ImGui::TableNextColumn();
        _images.draw( hint, ".png;.jpg;.tga", "Choose an image", path );
        ImGui::PopID();
    }
}
