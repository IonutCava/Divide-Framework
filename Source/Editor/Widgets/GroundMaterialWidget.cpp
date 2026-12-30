// Copyright (c) 2026 DIVIDE-Studio

#include "Headers/GroundMaterialWidget.h"

#include "Core/Headers/PlatformContext.h"
#include "Editor/Headers/NodeCreator.h"
#include "Editor/Headers/Utils.h"
#include "Platform/File/Headers/FileManagement.h"

namespace Divide
{
    namespace
    {
        constexpr const char*      DIALOG_NAME = "New Ground Material";
        constexpr FileDialogFilter IMAGE_FILTER{ "Images", "png;jpg;tga" };
    }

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
        if ( std::exchange( _dialogRequested, false ) )
        {
            ImGui::OpenPopup( DIALOG_NAME );
        }

        const F32 fontSize = ImGui::GetFontSize();
        ImGui::SetNextWindowPos( ImGui::GetMainViewport()->GetCenter(), ImGuiCond_Appearing, ImVec2( 0.5f, 0.5f ) );
        ImGui::SetNextWindowSize( ImVec2( fontSize * 40.f, 0.f ), ImGuiCond_Appearing );
        _isOpen = ImGui::BeginPopupModal( DIALOG_NAME );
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
        const bool  cancelled = Util::CancelButton( "Cancel", ImVec2( fontSize * 8.f, 0.f ) ) || ( !isWriting && !_images.isDialogOpen() && ImGui::Shortcut( ImGuiKey_Escape ) );
        ImGui::SameLine();
        ImGui::BeginDisabled( problem != nullptr );
        const bool confirmed = Util::ConfirmButton( "Create", ImVec2( fontSize * 8.f, 0.f ) );
        ImGui::EndDisabled();
        ImGui::EndDisabled();
        if ( isWriting )
        {
            ImGui::TextUnformatted( "Writing the images..." );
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
        DrawFieldLabel( "Name" );
        if ( DrawTextField( "##Name", "", _settings._name ) )
        {
            _nameProblem = GroundMaterialNameProblem( _settings._name );
        }

        ImGui::SeparatorText( "Images" );
        drawImage( "Colour", "Needed", _settings._colourFile );
        drawImage( "Roughness", "No image: the value below everywhere", _settings._roughnessFile );
        drawImage( "Normal", "No image: a smooth surface", _settings._normalFile );
        drawImage( "Height", "No image: a flat surface", _settings._heightFile );

        ImGui::Spacing();
        ImGui::BeginDisabled( !_settings._roughnessFile.empty() );
        DrawFieldLabel( "Roughness value" );
        Util::SliderFloat( "##Roughness", &_settings._roughness, 0.f, 1.f, "%.2f" );
        ImGui::EndDisabled();
        ImGui::BeginDisabled( _settings._normalFile.empty() );
        ImGui::Checkbox( "Green points down in the normal image (DirectX style)", &_settings._isGreenDown );
        ImGui::EndDisabled();
        ImGui::TextWrapped( "Use square images that repeat without a seam. They are copied to Assets/Terrain in three sizes, for every scene to use." );
    }

    void GroundMaterialWidget::drawImage( const char* label, const char* hint, string& path )
    {
        ImGui::PushID( label );
        DrawFieldLabel( label );
        _images.draw( hint, IMAGE_FILTER, "Choose an image", Paths::g_texturesLocation, path );
        ImGui::PopID();
    }
}
