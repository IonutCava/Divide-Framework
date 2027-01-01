// Copyright (c) 2026 DIVIDE-Studio

#include "Headers/SceneViewWindow.h"
#include "Editor/Headers/Utils.h"
#include "Editor/Headers/Editor.h"

#include "Editor/Widgets/Headers/ImGuiExtensions.h"

#include "Core/Headers/Application.h"
#include "Core/Headers/LoopTimingData.h"
#include "Core/Headers/PlatformContext.h"
#include "Platform/Video/Headers/GFXDevice.h"
#include "Platform/Video/Headers/GFXRTPool.h"
#include "Platform/Video/Textures/Headers/Texture.h"
#include "Rendering/Camera/Headers/Camera.h"

#include <imgui_internal.h>
#include <IconsForkAwesome.h>

namespace Divide
{

    SceneViewWindow::SceneViewWindow(Editor& parent, const Descriptor& descriptor)
        : NodePreviewWindow(parent, descriptor)
    {
        _originalName = descriptor.name;
    }

    namespace
    {
        constexpr ImGuizmo::OPERATION g_toolOperations[3][4]
        {
            { ImGuizmo::TRANSLATE, ImGuizmo::TRANSLATE_X, ImGuizmo::TRANSLATE_Y, ImGuizmo::TRANSLATE_Z },
            { ImGuizmo::ROTATE,    ImGuizmo::ROTATE_X,    ImGuizmo::ROTATE_Y,    ImGuizmo::ROTATE_Z },
            { ImGuizmo::SCALE,     ImGuizmo::SCALE_X,     ImGuizmo::SCALE_Y,     ImGuizmo::SCALE_Z }
        };

        [[nodiscard]] I32 ActiveTool( const TransformSettings& settings ) noexcept
        {
            if ( IsTranslationOperation( settings ) )
            {
                return 0;
            }
            if ( IsRotationOperation( settings ) )
            {
                return 1;
            }
            if ( IsScaleOperation( settings ) )
            {
                return 2;
            }
            return -1;
        }

        [[nodiscard]] U8 ActiveAxis( const TransformSettings& settings, const I32 tool ) noexcept
        {
            for ( U8 axis = 0u; axis < 4u; ++axis )
            {
                if ( g_toolOperations[tool][axis] == settings.currentGizmoOperation )
                {
                    return axis;
                }
            }
            return 0u;
        }

        void SelectTool( TransformSettings& settings, const I32 tool ) noexcept
        {
            const U8 axis = std::min( settings.previousAxisSelected[tool], U8{ 3u } );
            settings.currentGizmoOperation = g_toolOperations[tool][axis];
            settings.currentAxisSelected = axis;
        }

        void SelectAxis( TransformSettings& settings, const U8 axis ) noexcept
        {
            settings.currentAxisSelected = axis;
            const I32 tool = ActiveTool( settings );
            if ( tool >= 0 )
            {
                settings.currentGizmoOperation = g_toolOperations[tool][axis];
                settings.previousAxisSelected[tool] = axis;
            }
        }

        [[nodiscard]] F32 ToolbarInset()
        {
            return ImGui::GetFontSize() * 0.6f;
        }

        // Draws one toolbar row with larger buttons and room around it.
        template<typename DrawRow>
        void ToolbarRow( DrawRow&& drawRow )
        {
            const F32 fontSize = ImGui::GetFontSize();
            const F32 inset = ToolbarInset();
            ImGui::Dummy( ImVec2( 0.f, fontSize * 0.35f ) );
            ImGui::Indent( inset );
            ImGui::PushStyleVar( ImGuiStyleVar_FramePadding, ImVec2( fontSize * 0.7f, fontSize * 0.5f ) );
            ImGui::PushStyleVar( ImGuiStyleVar_ItemSpacing, ImVec2( fontSize * 0.4f, ImGui::GetStyle().ItemSpacing.y ) );
            drawRow();
            ImGui::PopStyleVar( 2 );
            ImGui::Unindent( inset );
            ImGui::Dummy( ImVec2( 0.f, fontSize * 0.35f ) );
        }

        [[nodiscard]] F32 AlignSection( const F32 width, const F32 fraction )
        {
            const ImGuiWindow* window = ImGui::GetCurrentWindow();
            const F32 inset = ToolbarInset();
            const F32 regionMin = window->ContentRegionRect.Min.x - window->Pos.x + window->Scroll.x + inset;
            const F32 regionMax = window->ContentRegionRect.Max.x - window->Pos.x + window->Scroll.x - inset;
            const F32 previousEnd = ImGui::GetItemRectMax().x - window->Pos.x + window->Scroll.x + ImGui::GetStyle().ItemSpacing.x * 4.f;
            const F32 start = std::max( regionMin + (regionMax - regionMin - width) * fraction, previousEnd );
            if ( start + width <= regionMax )
            {
                ImGui::SameLine( start );
            }
            return ImGui::GetCursorPosY();
        }

        [[nodiscard]] ImVec4 WithAlpha( ImVec4 colour, const F32 alpha ) noexcept
        {
            colour.w *= alpha;
            return colour;
        }

        // A small dim caption drawn centred in a row-tall box, so it does not shift the text baseline of the items that follow it.
        void GroupLabel( const char* text, const F32 rowHeight )
        {
            const F32 labelSize = ImGui::GetFontSize() * 0.8f;
            ImFont* font = ImGui::GetFont();
            const ImVec2 textSize = font->CalcTextSizeA( labelSize, FLT_MAX, 0.f, text );
            ImGui::Dummy( ImVec2( textSize.x, rowHeight ) );
            const ImVec2 min = ImGui::GetItemRectMin();
            ImGui::GetWindowDrawList()->AddText( font, labelSize, ImVec2( min.x, min.y + (rowHeight - textSize.y) * 0.5f ), ImGui::GetColorU32( ImGuiCol_TextDisabled ), text );
            ImGui::SameLine();
        }

        void SectionDivider( const F32 rowTop, const F32 rowHeight )
        {
            ImGui::SameLine();
            const ImVec2 pos = ImGui::GetCursorScreenPos();
            const F32 top = ImGui::GetWindowPos().y + rowTop + rowHeight * 0.15f;
            ImGui::GetWindowDrawList()->AddLine( ImVec2( pos.x, top ), ImVec2( pos.x, top + rowHeight * 0.7f ), ImGui::GetColorU32( ImGuiCol_Separator ) );
            ImGui::Dummy( ImVec2( 1.f, 1.f ) );
            ImGui::SameLine();
        }

        void PushSelectedStyle( const bool selected )
        {
            const ImVec4* colours = ImGui::GetStyle().Colors;
            ImGui::PushStyleColor( ImGuiCol_Button, selected ? colours[ImGuiCol_ButtonActive] : colours[ImGuiCol_Button] );
            ImGui::PushStyleColor( ImGuiCol_Border, selected ? Util::ThemeColours::Current()._accent : colours[ImGuiCol_Border] );
        }

        void PopSelectedStyle()
        {
            ImGui::PopStyleColor( 2 );
        }

        void ItemTooltip( const char* tooltip )
        {
            if ( ImGui::IsItemHovered( ImGuiHoveredFlags_AllowWhenDisabled ) )
            {
                ImGui::SetTooltip( "%s", tooltip );
            }
        }

        [[nodiscard]] const char* CopyTooltip( const bool play,
                                               const SceneViewCamera::PoseAccess access,
                                               const bool toEditor )
        {
            if ( play )
            {
                return LOCALE_TEXT( "EDITOR_SCENEVIEW_COPY_PAUSED_ONLY" );
            }

            switch ( access )
            {
                case SceneViewCamera::PoseAccess::WRITABLE:
                    return toEditor ? LOCALE_TEXT( "EDITOR_SCENEVIEW_COPY_TO_EDITOR" )
                                    : LOCALE_TEXT( "EDITOR_SCENEVIEW_COPY_TO_PLAYER" );
                case SceneViewCamera::PoseAccess::NO_CAMERA:
                    return LOCALE_TEXT( "EDITOR_SCENEVIEW_COPY_NO_PLAYER_CAM" );
                case SceneViewCamera::PoseAccess::OVERRIDDEN:
                    return LOCALE_TEXT( "EDITOR_SCENEVIEW_COPY_OVERRIDDEN" );
                case SceneViewCamera::PoseAccess::DRIVEN:
                    return toEditor ? LOCALE_TEXT( "EDITOR_SCENEVIEW_COPY_EDITOR_DRIVEN" )
                                    : LOCALE_TEXT( "EDITOR_SCENEVIEW_COPY_PLAYER_DRIVEN" );
                default: break;
            }
            return "";
        }

        // Buttons joined into one rounded pill; the selected segment is filled with the accent colour. Returns the clicked segment or -1.
        I32 SegmentedButtons( const char* id, const std::span<const char* const> labels, const std::span<const char* const> tooltips, const I32 selected )
        {
            constexpr size_t MaxSegments = 8u;
            DIVIDE_ASSERT( !labels.empty() && labels.size() <= MaxSegments && labels.size() == tooltips.size() );

            ImGui::PushID( id );
            const ImGuiStyle& style = ImGui::GetStyle();
            ImDrawList* drawList = ImGui::GetWindowDrawList();
            drawList->ChannelsSplit( 2 );
            drawList->ChannelsSetCurrent( 1 );

            ImGui::PushStyleVar( ImGuiStyleVar_ItemSpacing, ImVec2( 0.f, style.ItemSpacing.y ) );
            ImGui::PushStyleVar( ImGuiStyleVar_FrameBorderSize, 0.f );
            ImGui::PushStyleColor( ImGuiCol_Button, ImVec4( 0.f, 0.f, 0.f, 0.f ) );
            ImGui::PushStyleColor( ImGuiCol_ButtonHovered, ImVec4( 0.f, 0.f, 0.f, 0.f ) );
            ImGui::PushStyleColor( ImGuiCol_ButtonActive, ImVec4( 0.f, 0.f, 0.f, 0.f ) );

            std::array<ImVec2, MaxSegments> mins{};
            std::array<ImVec2, MaxSegments> maxs{};
            std::array<bool, MaxSegments> hovered{};
            std::array<bool, MaxSegments> active{};
            I32 clicked = -1;

            ImGui::BeginGroup();
            for ( size_t i = 0u; i < labels.size(); ++i )
            {
                if ( i > 0u )
                {
                    ImGui::SameLine();
                }
                if ( ImGui::Button( labels[i] ) )
                {
                    clicked = to_I32( i );
                }
                mins[i] = ImGui::GetItemRectMin();
                maxs[i] = ImGui::GetItemRectMax();
                hovered[i] = ImGui::IsItemHovered();
                active[i] = ImGui::IsItemActive();
                ItemTooltip( tooltips[i] );
            }
            ImGui::EndGroup();

            ImGui::PopStyleColor( 3 );
            ImGui::PopStyleVar( 2 );

            drawList->ChannelsSetCurrent( 0 );
            const ImVec2 groupMin = ImGui::GetItemRectMin();
            const ImVec2 groupMax = ImGui::GetItemRectMax();
            const F32 rounding = style.FrameRounding;
            drawList->AddRectFilled( groupMin, groupMax, ImGui::GetColorU32( ImGuiCol_FrameBg ), rounding );

            const size_t last = labels.size() - 1u;
            for ( size_t i = 0u; i < labels.size(); ++i )
            {
                ImU32 colour = 0u;
                if ( to_I32( i ) == selected )
                {
                    colour = ImGui::GetColorU32( ImGuiCol_ButtonActive );
                }
                else if ( active[i] )
                {
                    colour = ImGui::GetColorU32( ImGuiCol_FrameBgActive );
                }
                else if ( hovered[i] )
                {
                    colour = ImGui::GetColorU32( ImGuiCol_FrameBgHovered );
                }

                if ( colour != 0u )
                {
                    ImDrawFlags corners = ImDrawFlags_RoundCornersNone;
                    if ( i == 0u )
                    {
                        corners |= ImDrawFlags_RoundCornersLeft;
                    }
                    if ( i == last )
                    {
                        corners |= ImDrawFlags_RoundCornersRight;
                    }
                    drawList->AddRectFilled( mins[i], maxs[i], colour, rounding, corners );
                }
                else if ( i > 0u && to_I32( i - 1u ) != selected )
                {
                    const F32 gap = (maxs[i].y - mins[i].y) * 0.2f;
                    drawList->AddLine( ImVec2( mins[i].x, mins[i].y + gap ), ImVec2( mins[i].x, maxs[i].y - gap ), ImGui::GetColorU32( ImGuiCol_Border ) );
                }
            }
            drawList->AddRect( groupMin, groupMax, ImGui::GetColorU32( ImGuiCol_Border ), rounding );
            drawList->ChannelsMerge();
            ImGui::PopID();
            return clicked;
        }

        [[nodiscard]] F32 StateChipWidth( const char* text )
        {
            return ImGui::CalcTextSize( text ).x + ImGui::GetFontSize() * 2.04f;
        }

        // A rounded chip with a coloured dot naming the simulation state.
        void StateChip( const char* text, const ImVec4& colour, const F32 height, const F32 maxWidth = FLT_MAX )
        {
            const F32 fontSize = ImGui::GetFontSize();
            const ImVec2 textSize = ImGui::CalcTextSize( text );
            const F32 dotRadius = fontSize * 0.22f;
            const F32 padding = fontSize * 0.6f;
            const ImVec2 size( std::min( StateChipWidth( text ), maxWidth ), height );
            ImGui::Dummy( size );

            const ImVec2 min = ImGui::GetItemRectMin();
            ImDrawList* drawList = ImGui::GetWindowDrawList();
            drawList->AddRectFilled( min, ImVec2( min.x + size.x, min.y + size.y ), ImGui::GetColorU32( WithAlpha( colour, 0.16f ) ), height * 0.5f );
            drawList->PushClipRect( min, min + size, true );
            drawList->AddCircleFilled( ImVec2( min.x + padding + dotRadius, min.y + height * 0.5f ), dotRadius, ImGui::GetColorU32( colour ) );
            drawList->AddText( ImVec2( min.x + padding + dotRadius * 2.f + fontSize * 0.4f, min.y + (height - textSize.y) * 0.5f ), ImGui::GetColorU32( colour ), text );
            drawList->PopClipRect();
        }

        bool OutlineButton( const char* label, const ImVec4& colour, const bool enabled, const ImVec2& size )
        {
            ImGui::PushStyleColor( ImGuiCol_Button, ImVec4( 0.f, 0.f, 0.f, 0.f ) );
            ImGui::PushStyleColor( ImGuiCol_ButtonHovered, WithAlpha( colour, 0.18f ) );
            ImGui::PushStyleColor( ImGuiCol_ButtonActive, WithAlpha( colour, 0.32f ) );
            ImGui::PushStyleColor( ImGuiCol_Border, colour );
            ImGui::PushStyleColor( ImGuiCol_Text, colour );
            ImGui::PushStyleVar( ImGuiStyleVar_FrameBorderSize, 1.f );
            ImGui::BeginDisabled( !enabled );
            const bool pressed = ImGui::Button( label, size );
            ImGui::EndDisabled();
            ImGui::PopStyleVar();
            ImGui::PopStyleColor( 5 );
            return pressed;
        }

        [[nodiscard]] const char* StateName( const SimulationState state )
        {
            switch ( state )
            {
                case SimulationState::PLAYING:
                    return LOCALE_TEXT( "EDITOR_SCENEVIEW_STATE_PLAYING" );
                case SimulationState::PAUSED:
                    return LOCALE_TEXT( "EDITOR_SCENEVIEW_STATE_PAUSED" );
                default:
                    break;
            }
            return LOCALE_TEXT( "EDITOR_SCENEVIEW_STATE_STOPPED" );
        }

        [[nodiscard]] const ImVec4& StateColour( const SimulationState state ) noexcept
        {
            switch ( state )
            {
                case SimulationState::PLAYING:
                    return Util::ThemeColours::Current()._playing;
                case SimulationState::PAUSED:
                    return Util::ThemeColours::Current()._paused;
                default:
                    break;
            }
            return Util::ThemeColours::Current()._danger;
        }

        [[nodiscard]] Str<256> ResetPopupName()
        {
            return ImGui::LocalisedIconLabel( ICON_FK_EXCLAMATION_TRIANGLE, LOCALE_TEXT( "EDITOR_SCENEVIEW_RESET_POPUP_TITLE" ), "ResetSimulation" );
        }
    }

    RenderTargetID SceneViewWindow::GameViewRenderTarget() noexcept
    {
        return RenderTargetNames::BACK_BUFFER;
    }

    void SceneViewWindow::drawInternal()
    {
        PROFILE_SCOPE_AUTO( Profiler::Category::GUI );

        const SimulationState simulationState = _parent.simulationState();
        const char*           stateIcon       = ICON_FK_STOP_CIRCLE;
        switch ( simulationState )
        {
            case SimulationState::PLAYING:
                stateIcon = ICON_FK_PLAY_CIRCLE;
                break;
            case SimulationState::PAUSED:
                stateIcon = ICON_FK_PAUSE_CIRCLE;
                break;
            default:
                break;
        }
        // Write the icon into the existing window name. operator+ builds a temporary string every frame.
        Util::StringFormatTo( _descriptor.name, "{}{}", stateIcon, _originalName.c_str() );

        ToolbarRow(
            [this, simulationState]
            {
                drawSimulationToolbar( simulationState );
            } );
        drawResetDialog();

        const RenderTarget* rt = _parent.context().gfx().renderTargetPool().getRenderTarget(GameViewRenderTarget());
        const Handle<Texture> gameView = rt->getAttachment(RTAttachmentType::COLOUR, GFXDevice::ScreenTargets::ALBEDO)->texture();

        // Reserve last frame's measured transform toolbar height below the image.
        const ImGuiStyle& style = ImGui::GetStyle();
        const F32 transformToolbarHeight = _transformToolbarHeight > 0.f ? _transformToolbarHeight : ImGui::GetFontSize() * 3.f;
        NodePreviewWindow::drawInternal(gameView, transformToolbarHeight + style.ItemSpacing.y + style.WindowPadding.y + 2.f);
        drawViewportStateBorder( simulationState );
        drawCameraSpeed();

        const F32 toolbarStart = ImGui::GetCursorPosY();
        ToolbarRow(
            [this, simulationState]
            {
                drawTransformToolbar( simulationState == SimulationState::PLAYING );
            } );
        _transformToolbarHeight = ImGui::GetCursorPosY() - toolbarStart;
    }

    void SceneViewWindow::drawViewportStateBorder( const SimulationState simulationState ) const
    {
        if ( _imageMax.x <= _imageMin.x )
        {
            return;
        }

        const F32 thickness = std::max( 2.f, ImGui::GetFontSize() * 0.15f );
        const ImVec2 inset( thickness * 0.5f, thickness * 0.5f );
        ImGui::GetWindowDrawList()->AddRect( _imageMin + inset,
                                             _imageMax - inset,
                                             ImGui::GetColorU32( StateColour( simulationState ) ),
                                             0.f,
                                             thickness );
    }

    void SceneViewWindow::drawCameraSpeed() const
    {
        if ( _imageMax.x <= _imageMin.x || !Attorney::EditorSceneViewWindow::cameraControl( _parent ).showSpeed() )
        {
            return;
        }

        std::array<char, 64> text{};
        ImFormatString( text.data(), text.size(), LOCALE_TEXT( "EDITOR_SCENEVIEW_CAMERA_SPEED" ), _parent.editorCamera()->speedFactor().move );

        const F32 padding = ImGui::GetFontSize() * 0.6f;
        const ImVec2 size = ImGui::CalcTextSize( text.data() ) + ImVec2( padding, padding ) * 2.f;
        const ImVec2 min( ( _imageMin.x + _imageMax.x - size.x ) * 0.5f, _imageMax.y - size.y - padding * 2.f );
        ImDrawList* drawList = ImGui::GetWindowDrawList();
        drawList->AddRectFilled( min, min + size, ImGui::GetColorU32( ImGuiCol_PopupBg ), size.y * 0.5f );
        drawList->AddText( min + ImVec2( padding, padding ), ImGui::GetColorU32( ImGuiCol_Text ), text.data() );
    }

    void SceneViewWindow::selectTool( const I32 tool )
    {
        TransformSettings settings = _parent.getTransformSettings();
        if ( tool < 0 )
        {
            settings.currentAxisSelected = 0u;
        }
        else
        {
            SelectTool( settings, tool );
        }
        _parent.setTransformSettings( settings );
        Attorney::EditorSceneViewWindow::editorEnableGizmo( _parent, tool >= 0 );
    }

    void SceneViewWindow::drawSimulationToolbar( const SimulationState simulationState )
    {
        const bool         play      = simulationState == SimulationState::PLAYING;
        const bool         paused    = simulationState == SimulationState::PAUSED;
        const bool         stopped   = simulationState == SimulationState::STOPPED;
        const ImGuiStyle& style = ImGui::GetStyle();
        const F32 fontSize = ImGui::GetFontSize();
        const F32 rowTop = ImGui::GetCursorPosY();
        const F32 rowHeight = ImGui::GetFrameHeight();
        const ImGuiWindow* window = ImGui::GetCurrentWindow();
        const F32 regionMin = ImGui::GetCursorPosX();
        const F32 regionMax = std::max( regionMin + 1.f, window->ContentRegionRect.Max.x - window->Pos.x + window->Scroll.x - ToolbarInset() );
        const F32 availableWidth = regionMax - regionMin;
        const std::array<Str<256>, 5> labelBuffers
        {
            ImGui::LocalisedIconLabel( ICON_FK_PLAY, LOCALE_TEXT( "EDITOR_SCENEVIEW_PLAY" ), "PlaybackButton" ),
            ImGui::LocalisedIconLabel( ICON_FK_PAUSE, LOCALE_TEXT( "EDITOR_SCENEVIEW_PAUSE" ), "PlaybackButton" ),
            ImGui::LocalisedIconLabel( ICON_FK_UNDO, LOCALE_TEXT( "EDITOR_COMMON_RESET" ), "PlaybackButton" ),
            ImGui::LocalisedIconLabel( ICON_FK_STEP_FORWARD, LOCALE_TEXT( "EDITOR_SCENEVIEW_STEP_FRAME" ), "PlaybackButton" ),
            ImGui::LocalisedIconLabel( ICON_FK_FAST_FORWARD, LOCALE_TEXT( "EDITOR_SCENEVIEW_STEP_SECOND" ), "PlaybackButton" )
        };
        const std::array<const char*, 5> labels
        {
            labelBuffers[0].c_str(), labelBuffers[1].c_str(), labelBuffers[2].c_str(), labelBuffers[3].c_str(), labelBuffers[4].c_str()
        };
        const Str<256> compactFrame = ImGui::LocalisedLabel( LOCALE_TEXT( "EDITOR_SCENEVIEW_STEP_FRAME" ), "PlaybackButton" );
        const Str<256> compactSecond = ImGui::LocalisedLabel( LOCALE_TEXT( "EDITOR_SCENEVIEW_STEP_SECOND" ), "PlaybackButton" );
        const std::array<const char*, 5> compactLabels
        {
            ICON_FK_PLAY "###PlaybackButton", ICON_FK_PAUSE "###PlaybackButton",
            ICON_FK_UNDO "###PlaybackButton",
            compactFrame.c_str(), compactSecond.c_str()
        };
        const F32 stateWidth = std::max( { StateChipWidth( LOCALE_TEXT( "EDITOR_SCENEVIEW_STATE_PLAYING" ) ),
                                           StateChipWidth( LOCALE_TEXT( "EDITOR_SCENEVIEW_STATE_PAUSED" ) ),
                                           StateChipWidth( LOCALE_TEXT( "EDITOR_SCENEVIEW_STATE_STOPPED" ) ) } );
        const auto groupWidth = [&]( const auto& buttonLabels )
        {
            F32 width = style.ItemSpacing.x * to_F32( buttonLabels.size() - 1u );
            for ( const char* label : buttonLabels )
            {
                width += ImGui::CalcTextSize( label, nullptr, true ).x + style.FramePadding.x * 2.f;
            }
            return width;
        };
        ImGui::SetCursorPosX( regionMin );
        StateChip( StateName( simulationState ), StateColour( simulationState ), rowHeight, availableWidth );
        const ImVec2 stateMax = ImGui::GetItemRectMax() - window->Pos + window->Scroll;

        const auto& buttonLabels = stateWidth + style.ItemSpacing.x + groupWidth( labels ) <= availableWidth ? labels : compactLabels;
        const F32 playbackWidth = groupWidth( buttonLabels );
        const F32 playbackLeft = regionMin + std::max( (availableWidth - playbackWidth) * 0.5f, 0.f );
        F32 playbackRowTop = playbackLeft >= stateMax.x + style.ItemSpacing.x ? rowTop : stateMax.y + style.ItemSpacing.y;
        ImGui::SetCursorPos( ImVec2( playbackLeft, playbackRowTop ) );
        const auto nextItem = [&]( const F32 width )
        {
            const F32 previousEnd = ImGui::GetItemRectMax().x - window->Pos.x + window->Scroll.x;
            if ( previousEnd + style.ItemSpacing.x + width <= regionMax )
            {
                ImGui::SameLine();
            }
            else
            {
                playbackRowTop += rowHeight + style.ItemSpacing.y;
                ImGui::SetCursorPos( ImVec2( regionMin, playbackRowTop ) );
            }
        };

        ImGui::BeginGroup();
        for ( size_t i = 0u; i < buttonLabels.size(); ++i )
        {
            const F32 width = std::min( ImGui::CalcTextSize( buttonLabels[i], nullptr, true ).x + style.FramePadding.x * 2.f, availableWidth );
            if ( i > 0u )
            {
                nextItem( width );
            }
            ImGui::PushID( to_I32( i ) );
            bool pressed = false;
            if ( i == 2u )
            {
                pressed = OutlineButton( buttonLabels[i],
                                         Util::ThemeColours::Current()._danger,
                                         !stopped,
                                         ImVec2( width, rowHeight ) );
            }
            else
            {
                PushSelectedStyle( i == 0u ? play : i == 1u && paused );
                ImGui::BeginDisabled( ( i == 1u && stopped ) || ( i >= 3u && play ) );
                pressed = ImGui::Button( buttonLabels[i], ImVec2( width, rowHeight ) );
                ImGui::EndDisabled();
                PopSelectedStyle();
            }
            if ( pressed )
            {
                switch ( i )
                {
                    case 0u:
                        _parent.setSimulationState( SimulationState::PLAYING );
                        break;
                    case 1u:
                        _parent.setSimulationState( SimulationState::PAUSED );
                        break;
                    case 2u:
                        _resetConfirmRequested = true;
                        _resetSceneGUID        = Attorney::EditorSceneViewWindow::ActiveSceneGUID( _parent );
                        break;
                    case 3u:
                        Attorney::EditorSceneViewWindow::editorStepQueue( _parent, 1u );
                        break;
                    case 4u:
                        Attorney::EditorSceneViewWindow::editorStepQueue( _parent, TICKS_PER_SECOND );
                        break;
                    default:
                        break;
                }
            }
            if ( i == 4u && ImGui::IsItemHovered( ImGuiHoveredFlags_AllowWhenDisabled ) )
            {
                ImGui::SetTooltip( LOCALE_TEXT( "EDITOR_SCENEVIEW_TIP_STEP_SECOND_TICKS" ), TICKS_PER_SECOND );
            }
            else
            {
                const std::array<const char*, 5> tooltips
                {
                    LOCALE_TEXT( "EDITOR_SCENEVIEW_TIP_PLAY" ),
                    LOCALE_TEXT( "EDITOR_SCENEVIEW_TIP_PAUSE" ),
                    LOCALE_TEXT( "EDITOR_SCENEVIEW_TIP_RESET" ),
                    LOCALE_TEXT( "EDITOR_SCENEVIEW_TIP_STEP_FRAME" ),
                    LOCALE_TEXT( "EDITOR_SCENEVIEW_TIP_STEP_SECOND" )
                };
                ItemTooltip( tooltips[i] );
            }
            ImGui::PopID();
        }
        ImGui::EndGroup();
        const ImVec2 playbackMax = ImGui::GetItemRectMax() - window->Pos + window->Scroll;

        const Camera* effectiveCamera = Attorney::EditorSceneViewWindow::effectiveSceneViewCamera(_parent);
        const bool hasCamera = effectiveCamera != nullptr && effectiveCamera->resourceName().length() > 0u;
        const char* fullName = hasCamera ? effectiveCamera->resourceName().c_str() : LOCALE_TEXT( "EDITOR_SCENEVIEW_NO_CAMERA" );
        constexpr size_t maxShownCharacters = 28u;
        std::array<char, maxShownCharacters + 4u> shownName{};
        if (std::strlen(fullName) > maxShownCharacters)
        {
            std::memcpy(shownName.data(), fullName, maxShownCharacters - 3u);
            std::memcpy(shownName.data() + maxShownCharacters - 3u, "...", 4u);
        }
        else
        {
            std::memcpy(shownName.data(), fullName, std::strlen(fullName) + 1u);
        }

        const char* cameraCaption = LOCALE_TEXT( "EDITOR_SCENEVIEW_GROUP_CAMERA" );
        const F32 captionWidth = ImGui::GetFont()->CalcTextSizeA( fontSize * 0.8f, FLT_MAX, 0.f, cameraCaption ).x;
        const bool showCaption = captionWidth + style.ItemSpacing.x + fontSize * 3.f <= availableWidth;
        const F32 captionSpace = showCaption ? captionWidth + style.ItemSpacing.x : 0.f;
        const F32 cameraChipWidth = std::min( StateChipWidth( shownName.data() ), availableWidth - captionSpace );
        const F32 cameraLeft = regionMax - captionSpace - cameraChipWidth;
        const bool sameRow = playbackRowTop == rowTop && playbackMax.x + fontSize <= cameraLeft;
        const F32 cameraRowTop = sameRow ? rowTop : playbackMax.y + style.ItemSpacing.y;
        ImGui::SetCursorPos( ImVec2( cameraLeft, cameraRowTop ) );
        ImGui::BeginGroup();
        if ( showCaption )
        {
            GroupLabel( cameraCaption, rowHeight );
        }
        StateChip(shownName.data(), hasCamera ? Util::ThemeColours::Current()._accent : ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled), rowHeight, cameraChipWidth);
        ImGui::EndGroup();
        if ( effectiveCamera == _parent.editorCamera() )
        {
            ItemTooltip( LOCALE_TEXT( "EDITOR_SCENEVIEW_TIP_CAMERA_CONTROLS" ) );
        }
        else
        {
            ItemTooltip(fullName);
        }

        ImGui::SetCursorPos( ImVec2( regionMin, cameraRowTop + rowHeight + style.ItemSpacing.y ) );
    }

    void SceneViewWindow::drawTransformToolbar( const bool play )
    {
        const bool enableGizmo = Attorney::EditorSceneViewWindow::editorEnabledGizmo(_parent);
        TransformSettings settings = _parent.getTransformSettings();
        const I32 activeTool = enableGizmo ? ActiveTool(settings) : -1;
        const bool transformLocked = play || !enableGizmo;
        const ImGuiStyle& style = ImGui::GetStyle();
        const F32 rowHeight = ImGui::GetFrameHeight();
        const F32 groupGap = ImGui::GetFontSize();

        ImGui::BeginGroup();
        GroupLabel( LOCALE_TEXT( "EDITOR_SCENEVIEW_GROUP_TOOLS" ), rowHeight );
        if (play)
        {
            ImGui::BeginDisabled();
        }
        constexpr std::array<const char*, 4> toolLabels{ ICON_FK_MOUSE_POINTER, ICON_FK_ARROWS, ICON_FK_REPEAT, ICON_FK_EXPAND };
        const std::array<const char*, 4> toolTooltips
        {
            LOCALE_TEXT( "EDITOR_SCENEVIEW_TOOL_SELECT" ),
            LOCALE_TEXT( "EDITOR_SCENEVIEW_TOOL_TRANSLATE" ),
            LOCALE_TEXT( "EDITOR_SCENEVIEW_TOOL_ROTATE" ),
            LOCALE_TEXT( "EDITOR_SCENEVIEW_TOOL_SCALE" )
        };
        const I32 clickedTool = SegmentedButtons("##Tools", toolLabels, toolTooltips, activeTool + 1);
        if ( clickedTool >= 0 )
        {
            selectTool(clickedTool - 1);
            settings = _parent.getTransformSettings();
        }
        if (play)
        {
            ImGui::EndDisabled();
        }

        ImGui::SameLine(0.f, groupGap);
        GroupLabel( LOCALE_TEXT( "EDITOR_SCENEVIEW_GROUP_SPACE" ), rowHeight );
        if (transformLocked)
        {
            ImGui::BeginDisabled();
        }
        const std::array<const char*, 2> spaceLabels
        {
            LOCALE_TEXT( "EDITOR_SCENEVIEW_SPACE_LOCAL" ),
            LOCALE_TEXT( "EDITOR_SCENEVIEW_SPACE_WORLD" )
        };
        const std::array<const char*, 2> spaceTooltips
        {
            LOCALE_TEXT( "EDITOR_SCENEVIEW_SPACE_LOCAL_TIP" ),
            LOCALE_TEXT( "EDITOR_SCENEVIEW_SPACE_WORLD_TIP" )
        };
        const I32 clickedSpace = SegmentedButtons("##Space", spaceLabels, spaceTooltips, settings.currentGizmoMode == ImGuizmo::LOCAL ? 0 : 1);
        if (clickedSpace >= 0)
        {
            settings.currentGizmoMode = clickedSpace == 0 ? ImGuizmo::LOCAL : ImGuizmo::WORLD;
        }
        if (transformLocked)
        {
            ImGui::EndDisabled();
        }
        if (play)
        {
            ImGui::SameLine(0.f, groupGap);
            ImGui::AlignTextToFramePadding();
            const Str<256> lockedLabel = ImGui::LocalisedIconLabel( ICON_FK_LOCK, LOCALE_TEXT( "EDITOR_SCENEVIEW_LOCKED_PLAYING" ) );
            ImGui::TextColored( Util::ThemeColours::Current()._paused, "%s", lockedLabel.c_str() );
        }
        ImGui::EndGroup();

        const F32 axisRowTop = AlignSection(_sectionWidths[to_base(Section::TRANSFORM_CENTRE)], 0.5f);
        ImGui::BeginGroup();
        GroupLabel( LOCALE_TEXT( "EDITOR_SCENEVIEW_GROUP_AXIS" ), rowHeight );
        if (transformLocked)
        {
            ImGui::BeginDisabled();
        }
        const char* axisTooltips[] =
        {
            LOCALE_TEXT( "EDITOR_SCENEVIEW_AXIS_X_TIP" ),
            LOCALE_TEXT( "EDITOR_SCENEVIEW_AXIS_Y_TIP" ),
            LOCALE_TEXT( "EDITOR_SCENEVIEW_AXIS_Z_TIP" )
        };
        for (U8 axis = 1u; axis <= 3u; ++axis)
        {
            if (axis > 1u)
            {
                ImGui::SameLine();
            }
            const bool selected = settings.currentAxisSelected == axis;
            const ImVec4 colour = selected ? Util::Colours[axis - 1u] : WithAlpha(Util::Colours[axis - 1u], 0.35f);
            Util::PushButtonStyle(true, colour, Util::ColoursHovered[axis - 1u], Util::Colours[axis - 1u]);
            if (button(true, Util::FieldLabels[axis - 1u], axisTooltips[axis - 1u]))
            {
                SelectAxis(settings, axis);
            }
            Util::PopButtonStyle();
        }
        ImGui::SameLine();
        PushSelectedStyle(settings.currentAxisSelected == 0u);
        if ( button( true, LOCALE_TEXT( "EDITOR_SCENEVIEW_AXIS_ALL" ), LOCALE_TEXT( "EDITOR_SCENEVIEW_AXIS_ALL_TIP" ) ) )
        {
            SelectAxis(settings, 0u);
        }
        PopSelectedStyle();

        SectionDivider(axisRowTop, rowHeight);
        ImGui::Checkbox( LOCALE_TEXT( "EDITOR_SCENEVIEW_SNAP" ), &settings.useSnap );
        const I32 snapTool = ActiveTool(settings);
        if (settings.useSnap && snapTool >= 0)
        {
            F32* snapValues = snapTool == 0 ? settings.snapTranslation : snapTool == 1 ? settings.snapRotation : settings.snapScale;
            const F32 maxValue = snapTool == 1 ? 180.f : 1000.f;
            const U8 activeAxis = ActiveAxis(settings, snapTool);
            const ImGuiInputTextFlags flags = Util::GetDefaultFlagsForSettings(transformLocked, false, false);
            const F32 fieldWidth = ImGui::GetFontSize() * 5.f;
            const F32 pairWidth = Util::GetLineHeight() + 3.f + style.ItemSpacing.x + fieldWidth;
            const F32 rowRight = ImGui::GetCurrentWindow()->ContentRegionRect.Max.x - ToolbarInset();
            ImGui::PushItemWidth(fieldWidth);
            // The snap fields' reset buttons share the axis buttons' X/Y/Z labels
            ImGui::PushID("##Snap");
            // ImGuizmo snaps rotation and scale with a single value when every axis is active
            const bool singleValue = activeAxis == 0u && snapTool != 0;
            for (U8 i = 0u; i < 3u; ++i)
            {
                if ((activeAxis != 0u && activeAxis != i + 1u) || (singleValue && i > 0u))
                {
                    continue;
                }
                if (ImGui::GetItemRectMax().x + style.ItemSpacing.x + pairWidth <= rowRight)
                {
                    ImGui::SameLine();
                }
                Util::DrawVecComponent<F32, false>(ImGuiDataType_Float,
                                                   singleValue ? ICON_FK_UNDO : Util::FieldLabels[i],
                                                   snapValues[i],
                                                   0.f,
                                                   0.001f,
                                                   maxValue,
                                                   0.f,
                                                   0.f,
                                                   singleValue ? style.Colors[ImGuiCol_Button] : Util::Colours[i],
                                                   singleValue ? style.Colors[ImGuiCol_ButtonHovered] : Util::ColoursHovered[i],
                                                   singleValue ? style.Colors[ImGuiCol_ButtonActive] : Util::Colours[i],
                                                   flags);
            }
            ImGui::PopID();
            ImGui::PopItemWidth();
        }
        if (transformLocked)
        {
            ImGui::EndDisabled();
        }
        ImGui::EndGroup();
        _sectionWidths[to_base(Section::TRANSFORM_CENTRE)] = ImGui::GetItemRectSize().x;

        _parent.setTransformSettings(settings);

        const F32 viewRowTop = AlignSection(_sectionWidths[to_base(Section::TRANSFORM_RIGHT)], 1.f);
        ImGui::BeginGroup();
        GroupLabel( LOCALE_TEXT( "EDITOR_SCENEVIEW_GROUP_VIEW" ), rowHeight );
        const SceneViewCamera::CameraPair cameras        = Attorney::EditorSceneViewWindow::SceneViewCameras( _parent );
        const SceneViewCamera::PoseAccess playerToEditor = cameras.access( true );
        const SceneViewCamera::PoseAccess editorToPlayer = cameras.access( false );
        if ( button( !play && playerToEditor == SceneViewCamera::PoseAccess::WRITABLE,
                     ICON_FK_GAMEPAD " " ICON_FK_LONG_ARROW_RIGHT " " ICON_FK_CAMERA_RETRO,
                     CopyTooltip( play, playerToEditor, true ) ) )
        {
            Attorney::EditorSceneViewWindow::CopySceneViewCamera( _parent, true );
        }
        ImGui::SameLine();
        if ( button( !play && editorToPlayer == SceneViewCamera::PoseAccess::WRITABLE,
                     ICON_FK_CAMERA_RETRO " " ICON_FK_LONG_ARROW_RIGHT " " ICON_FK_GAMEPAD,
                     CopyTooltip( play, editorToPlayer, false ) ) )
        {
            Attorney::EditorSceneViewWindow::CopySceneViewCamera( _parent, false );
        }
        ImGui::SameLine();

        const SceneViewCamera::PoseAccess linkAccess = play ? playerToEditor : editorToPlayer;
        const bool                        canLink    = linkAccess == SceneViewCamera::PoseAccess::WRITABLE;
        const bool                        isLinked   = Attorney::EditorSceneViewWindow::IsCameraLinkEnabled( _parent );

        const char* linkTooltip = canLink
            ? LOCALE_TEXT( "EDITOR_SCENEVIEW_LINK_TIP" )
            : CopyTooltip( false, linkAccess, play );
        PushSelectedStyle( isLinked );
        const Str<256> linkLabel = ImGui::LocalisedIconLabel( isLinked ? ICON_FK_LINK : ICON_FK_CHAIN_BROKEN, LOCALE_TEXT( "EDITOR_SCENEVIEW_LINK" ), "CameraLink" );
        if ( button( isLinked || canLink,
                     linkLabel.c_str(),
                     linkTooltip ) )
        {
            Attorney::EditorSceneViewWindow::SetCameraLinkEnabled( _parent, !isLinked );
        }
        PopSelectedStyle();
        ImGui::SameLine();
        if ( button( !play, ICON_FK_HOME, LOCALE_TEXT( "EDITOR_SCENEVIEW_FRAME_SCENE_TIP" ) ) )
        {
            Attorney::EditorSceneViewWindow::frameScene( _parent );
        }

        SectionDivider(viewRowTop, rowHeight);
        const bool gridEnabled = _parent.infiniteGridEnabledScene();
        PushSelectedStyle(gridEnabled);
        const Str<256> gridLabel = ImGui::LocalisedIconLabel( ICON_FK_TH, LOCALE_TEXT( "EDITOR_SCENEVIEW_GRID" ) );
        if ( button( true, gridLabel.c_str(), LOCALE_TEXT( "EDITOR_SCENEVIEW_GRID_TIP" ) ) )
        {
            _parent.infiniteGridEnabledScene(!gridEnabled);
        }
        PopSelectedStyle();
        ImGui::EndGroup();
        _sectionWidths[to_base(Section::TRANSFORM_RIGHT)] = ImGui::GetItemRectSize().x;
    }

    void SceneViewWindow::drawResetDialog()
    {
        if ( !_resetConfirmRequested )
        {
            return;
        }

        const Str<256> resetPopupName = ResetPopupName();
        Util::OpenCenteredPopup( resetPopupName.c_str() );

        if ( ImGui::BeginPopupModal( resetPopupName.c_str(), nullptr, ImGuiWindowFlags_AlwaysAutoResize ) )
        {
            ImGui::TextUnformatted( LOCALE_TEXT( "EDITOR_SCENEVIEW_RESET_POPUP_BODY" ) );
            ImGui::TextDisabled( "%s", LOCALE_TEXT( "EDITOR_SCENEVIEW_RESET_POPUP_NOTE" ) );
            ImGui::Spacing();
            ImGui::Separator();
            ImGui::Spacing();

            const F32 buttonWidth = ImGui::GetFontSize() * 8.f;
            bool close = ImGui::IsKeyPressed( ImGuiKey_Escape ) ||
                         _resetSceneGUID != Attorney::EditorSceneViewWindow::ActiveSceneGUID( _parent );
            if ( Util::CancelButton( LOCALE_TEXT( "EDITOR_COMMON_CANCEL" ), ImVec2( buttonWidth, 0 ) ) )
            {
                close = true;
            }
            ImGui::SetItemDefaultFocus();
            ImGui::SameLine();
            const Str<256> resetLabel = ImGui::LocalisedIconLabel( ICON_FK_UNDO, LOCALE_TEXT( "EDITOR_COMMON_RESET" ) );
            if ( !close && Util::ConfirmButton( resetLabel.c_str(), ImVec2( buttonWidth, 0 ) ) )
            {
                _parent.setSimulationState( SimulationState::STOPPED );
                close = true;
            }

            if ( close )
            {
                ImGui::CloseCurrentPopup();
                _resetConfirmRequested = false;
            }
            ImGui::EndPopup();
        }
    }
} //namespace Divide
