

#include "Headers/NodePreviewWindow.h"
#include "Rendering/Camera/Headers/Camera.h"

#include "Editor/Headers/Editor.h"
#include "Editor/Widgets/Headers/ImGuiExtensions.h"

#include "Core/Headers/PlatformContext.h"
#include "Core/Headers/RenderResolution.h"
#include "Core/Resources/Headers/ResourceCache.h"

#include "Platform/Headers/DisplayWindow.h"
#include "Platform/Video/Headers/GFXDevice.h"
#include "Platform/Video/Textures/Headers/Texture.h"
#include "Utility/Headers/Localization.h"

#include <imgui_internal.h>

namespace Divide
{
    namespace
    {
        [[nodiscard]] F32 SinHalfFittingAngle( const Camera& camera )
        {
            return std::sin( Angle::to_RADIANS( std::min( camera.snapshot()._fov, camera.getHorizontalFoV() ) ) * 0.5f );
        }

        void DrawEmptyPreviewMessage( const Rect<I32>& imageRect )
        {
            if ( imageRect.z <= 0 || imageRect.w <= 0 )
            {
                return;
            }

            const std::array<const char*, 3u> lines
            {
                LOCALE_TEXT( "EDITOR_NODE_PREVIEW_EMPTY_LINE1" ),
                LOCALE_TEXT( "EDITOR_NODE_PREVIEW_EMPTY_LINE2" ),
                LOCALE_TEXT( "EDITOR_NODE_PREVIEW_EMPTY_LINE3" )
            };

            ImDrawList* drawList = ImGui::GetWindowDrawList();
            const F32 lineHeight = ImGui::GetTextLineHeightWithSpacing();
            const F32 centreX = to_F32( imageRect.x ) + to_F32( imageRect.z ) * 0.5f;
            F32 y = to_F32( imageRect.y ) + (to_F32( imageRect.w ) - lineHeight * to_F32( lines.size() )) * 0.5f;
            for ( const char* line : lines )
            {
                const ImVec2 size = ImGui::CalcTextSize( line );
                drawList->AddText( ImVec2( centreX - size.x * 0.5f, y ), ImGui::GetColorU32( ImGuiCol_Text ), line );
                y += lineHeight;
            }
        }

        void DrawPreviewTexture( const Handle<Texture> image )
        {
            const ImVec2 cursor    = ImGui::GetCursorPos();
            const ImVec2 available = ImGui::GetContentRegionAvail();
            const ImVec2 imageSize( to_F32( Get( image )->width() ), to_F32( Get( image )->height() ) );
            const F32    scale     = std::min( available.x / imageSize.x, available.y / imageSize.y );
            if ( scale > 0.f )
            {
                const bool flipImages = !ImageTools::UseUpperLeftOrigin();
                ImGui::SetCursorPos( cursor + ( available - imageSize * scale ) * 0.5f );
                ImGui::Image( to_TexID( image ), imageSize * scale, { 0.f, flipImages ? 1.f : 0.f }, { 1.f, flipImages ? 0.f : 1.f } );
            }
        }
    }

    NodePreviewWindow::NodePreviewWindow( Editor& parent, const Descriptor& descriptor )
        : DockedWindow( parent, descriptor )
    {
        _originalName = descriptor.name;
    }

    void NodePreviewWindow::UpdateCamera( Camera& camera,
                                          const float3& centre,
                                          const F32 radius,
                                          const bool frameSubject )
    {
        if ( frameSubject && radius > EPSILON_F32 )
        {
            const F32 distance = radius * 1.1f / SinHalfFittingAngle( camera );
            camera.minRadius( radius * 0.1f );
            camera.maxRadius( distance * 10.f );
            camera.curRadius( distance );
            camera.setProjection( camera.snapshot()._fov, float2{ radius * 0.01f, camera.maxRadius() + radius * 2.f } );
        }
        camera.curRadius( std::clamp( camera.curRadius(), camera.minRadius(), camera.maxRadius() ) );
        camera.setEye( centre - camera.viewMatrix().getForwardDirection() * camera.curRadius() );
        camera.updateLookAt();
    }

    void NodePreviewWindow::ResizeCamera( Camera& camera, const F32 aspectRatio )
    {
        const F32 previous  = SinHalfFittingAngle( camera );
        ResizePerspectiveCamera( camera, aspectRatio );
        const F32 scale     = previous / SinHalfFittingAngle( camera );
        const F32 farChange = camera.maxRadius() * ( scale - 1.f );
        camera.curRadius( camera.curRadius() * scale );
        camera.minRadius( camera.minRadius() * scale );
        camera.maxRadius( camera.maxRadius() * scale );
        camera.setProjection( camera.snapshot()._fov, camera.snapshot()._zPlanes + float2{ 0.f, farChange } );
    }

    void NodePreviewWindow::OrbitCamera( Camera& camera, const F32 xRel, const F32 yRel ) noexcept
    {
        if ( xRel != 0.f || yRel != 0.f )
        {
            // Drag deltas already integrate motion; Camera::rotate would scale them by frame time again.
            const quatf yaw( WORLD_Y_AXIS, Angle::to_RADIANS( Angle::DEGREES_F{ xRel * Config::EditorPreview::ORBIT_DEGREES_PER_PIXEL } ) );
            const quatf pitch( WORLD_X_AXIS, Angle::to_RADIANS( Angle::DEGREES_F{ yRel * Config::EditorPreview::ORBIT_DEGREES_PER_PIXEL } ) );
            camera.setOrientation( pitch * camera.snapshot()._orientation * yaw );
        }
    }

    void NodePreviewWindow::ZoomCamera( Camera& camera, const I32 ticks ) noexcept
    {
        if ( ticks != 0 )
        {
            camera.curRadius( std::clamp( camera.curRadius() * std::pow( Config::EditorPreview::ZOOM_STEP_PER_TICK, to_F32( ticks ) ),
                                          camera.minRadius(),
                                          camera.maxRadius() ) );
        }
    }

    void NodePreviewWindow::drawInternal()
    {
        const ImVec2 cursor     = ImGui::GetCursorPos();
        const ImVec2 windowSize = ImGui::GetWindowSize();
        _previewSize = vec2<U16>( to_U16( std::max( 1.f, windowSize.x - cursor.x ) ),
                                  to_U16( std::max( 1.f, windowSize.y - cursor.y ) ) );

        if ( _parent.nodePreviewHasNode() )
        {
            const RenderTarget*   rt       = _parent.getNodePreviewTarget()._rt;
            const Handle<Texture> gameView = rt->getAttachment( RTAttachmentType::COLOUR )->texture();
            drawInternal( gameView, 0.f );
        }
        else
        {
            _imageMin     = _imageMax = ImVec2( 0.f, 0.f );
            _sceneRect[0] = _sceneRect[1] = {};
            if ( _parent.previewTexture() != INVALID_HANDLE<Texture> )
            {
                DrawPreviewTexture( _parent.previewTexture() );
                return;
            }
            const ImRect& contentRect = ImGui::GetCurrentWindow()->ContentRegionRect;
            DrawEmptyPreviewMessage( { to_I32( contentRect.Min.x ), to_I32( contentRect.Min.y ),
                                       to_I32( contentRect.GetWidth() ), to_I32( contentRect.GetHeight() ) } );
        }
    }

    bool NodePreviewWindow::button( const bool enabled, const char* label, const char* tooltip, const bool small )
    {
        if ( !enabled )
        {
            ImGui::BeginDisabled();
        }
        const bool ret = small ? ImGui::SmallButton( label ) : ImGui::Button( label );
        if ( !enabled )
        {
            ImGui::EndDisabled();
        }

        if ( ImGui::IsItemHovered( ImGuiHoveredFlags_AllowWhenDisabled ) )
        {
            ImGui::SetTooltip( "%s", tooltip );
        }

        return ret;
    }

    void NodePreviewWindow::DrawImage( ImDrawList& drawList, const Handle<Texture> image, const ImVec2 min, const ImVec2 max )
    {
        static IMGUICallbackData defaultData{ ._flip = false };
        static IMGUICallbackData previewData{ ._flip = false, ._opaquePreview = true };

        const ImDrawCallback setPreviewState = []( [[maybe_unused]] const ImDrawList* parent_list, const ImDrawCmd* imCmd ) -> void
        {
            IMGUICallbackData* data = static_cast<IMGUICallbackData*>(imCmd->UserCallbackData);
            DIVIDE_ASSERT( data->_cmdBuffer != nullptr );

            GFX::EnqueueCommand<GFX::SendPushConstantsCommand>( *data->_cmdBuffer )->_fastData = IMGUICallbackToPushConstants( *data, false );
        };

        const bool flipImages = !ImageTools::UseUpperLeftOrigin();
        const ImVec2 uv0{ 0.f, flipImages ? 1.f : 0.f };
        const ImVec2 uv1{ 1.f, flipImages ? 0.f : 1.f };
        drawList.AddCallback( setPreviewState, &previewData );
        drawList.AddImage( to_TexID( image ), min, max, uv0, uv1 );
        drawList.AddCallback( setPreviewState, &defaultData );
    }

    void NodePreviewWindow::drawInternal( const Handle<Texture> tex, const F32 bottomReserve )
    {
        PROFILE_SCOPE_AUTO( Profiler::Category::GUI );

        // Stays empty unless the image is added this frame, so nothing is drawn or clicked around last frame's bounds
        _imageMin = _imageMax = ImVec2( 0.f, 0.f );
        _sceneRect[0] = _sceneRect[1] = Rect<I32>( 0, 0, 0, 0 );

        DIVIDE_ASSERT( tex != INVALID_HANDLE<Texture> );


        const ImVec2 curPos = ImGui::GetCursorPos();
        const ImVec2 wndSz( ImGui::GetWindowSize().x - curPos.x - ( bottomReserve > 0.f ? 30.f : 0.f ), ImGui::GetWindowSize().y - curPos.y - bottomReserve );
        _previewSize = vec2<U16>( to_U16( std::max( 1.f, wndSz.x ) ), to_U16( std::max( 1.f, wndSz.y ) ) );

        ImGuiWindow* window = ImGui::GetCurrentWindow();
        if ( wndSz.x <= 0.f || wndSz.y <= 0.f )
        {
            return;
        }

        const ImRect bb( window->DC.CursorPos, ImVec2( window->DC.CursorPos.x + wndSz.x, window->DC.CursorPos.y + wndSz.y ) );
        ImGui::ItemSize( bb );
        if ( ImGui::ItemAdd( bb, ImGui::GetID("##nodePreviewRect") ) )
        {
            Texture* texPtr = Get(tex);
            const I32 w = to_I32( texPtr->width() );
            const I32 h = to_I32( texPtr->height() );
            ImVec2 imageSz = wndSz - ImVec2( 0.2f, 0.2f );
            ImVec2 remainingWndSize( 0, 0 );
            const F32 aspectRatio = w / to_F32( h );

            const F32 wndAspectRatio = wndSz.x / wndSz.y;
            if ( aspectRatio >= wndAspectRatio )
            {
                imageSz.y = imageSz.x / aspectRatio;
                remainingWndSize.y = wndSz.y - imageSz.y;
            }
            else
            {
                imageSz.x = imageSz.y * aspectRatio;
                remainingWndSize.x = wndSz.x - imageSz.x;
            }

            const ImVec2 uvExtension = ImVec2( 1.f, 1.f );
            if ( remainingWndSize.x > 0 )
            {
                const F32 remainingSizeInUVSpace = remainingWndSize.x / imageSz.x;
                const F32 deltaUV = uvExtension.x;
                const F32 remainingUV = 1.f - deltaUV;
                if ( deltaUV < 1 )
                {
                    const F32 adder = remainingUV < remainingSizeInUVSpace ? remainingUV : remainingSizeInUVSpace;
                    remainingWndSize.x -= adder * imageSz.x;
                    imageSz.x += adder * imageSz.x;
                }
            }
            if ( remainingWndSize.y > 0 )
            {
                const F32 remainingSizeInUVSpace = remainingWndSize.y / imageSz.y;
                const F32 deltaUV = uvExtension.y;
                const F32 remainingUV = 1.f - deltaUV;
                if ( deltaUV < 1 )
                {
                    const F32 adder = remainingUV < remainingSizeInUVSpace ? remainingUV : remainingSizeInUVSpace;
                    remainingWndSize.y -= adder * imageSz.y;
                    imageSz.y += adder * imageSz.y;
                }
            }

            ImVec2 startPos = bb.Min, endPos;
            startPos.x += remainingWndSize.x * .5f;
            startPos.y += remainingWndSize.y * .5f;
            endPos.x = startPos.x + imageSz.x;
            endPos.y = startPos.y + imageSz.y;

            DrawImage( *window->DrawList, tex, startPos, endPos );

            _imageMin = startPos;
            _imageMax = endPos;
            updateBounds( { startPos.x, startPos.y, imageSz.x, imageSz.y } );
        }
    }

    void NodePreviewWindow::updateBounds( Rect<I32> imageRect )
    {
        const DisplayWindow* displayWindow = static_cast<DisplayWindow*>(ImGui::GetCurrentWindow()->Viewport->PlatformHandle);
        // We might be dragging the window
        if ( displayWindow != nullptr )
        {
            _sceneRect[0] = imageRect;
            _sceneRect[1] = imageRect;
            _sceneRect[1].x -= displayWindow->getPosition().x;
            _sceneRect[1].y -= displayWindow->getPosition().y;
        }
    }

    const Rect<I32>& NodePreviewWindow::sceneRect( const bool globalCoords ) const noexcept
    {
        return  _sceneRect[globalCoords ? 0 : 1];
    }

} //namespace Divide
