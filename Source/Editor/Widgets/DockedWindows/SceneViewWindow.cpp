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

        // Places the next item vertically centred on a row that starts at rowTop (window coordinates).
        void CentreOnRow( const F32 rowTop, const F32 rowHeight, const F32 itemHeight )
        {
            ImGui::SetCursorPosY( rowTop + (rowHeight - itemHeight) * 0.5f );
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
                                               const bool toEditor ) noexcept
        {
            if ( play )
            {
                return "Camera copies are available while paused or stopped.";
            }

            switch ( access )
            {
                case SceneViewCamera::PoseAccess::WRITABLE:
                    return toEditor ? "Copy the player's camera position, orientation and lens to the editor camera once.\nUse Link to keep them in sync."
                                    : "Copy the editor camera's position, orientation and lens to the player's own camera once.\nUse Link to keep them in sync.";
                case SceneViewCamera::PoseAccess::NO_CAMERA:
                    return "There is no player camera.";
                case SceneViewCamera::PoseAccess::OVERRIDDEN:
                    return "The scene's gameplay camera override controls the player's camera, so it is not overwritten.";
                case SceneViewCamera::PoseAccess::DRIVEN:
                    return toEditor ? "The editor camera is scripted or driven by a camera track."
                                    : "The player's camera is scripted, target-driven or driven by a camera track, so it is not overwritten.";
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

        // A button with a title line and a smaller, dimmer detail line under it.
        bool TwoLineButton( const char* id, const char* title, const char* detail, const bool enabled, const char* tooltip, const F32 height )
        {
            const ImGuiStyle& style = ImGui::GetStyle();
            const F32 fontSize = ImGui::GetFontSize();
            const F32 detailSize = fontSize * 0.78f;
            ImFont* font = ImGui::GetFont();
            const ImVec2 titleSize = font->CalcTextSizeA( fontSize, FLT_MAX, 0.f, title );
            const ImVec2 detailTextSize = font->CalcTextSizeA( detailSize, FLT_MAX, 0.f, detail );
            const ImVec2 size( std::max( titleSize.x, detailTextSize.x ) + style.FramePadding.x * 2.f, height );

            if ( !enabled )
            {
                ImGui::BeginDisabled();
            }
            const bool pressed = ImGui::InvisibleButton( id, size, ImGuiButtonFlags_EnableNav );
            const ImVec2 min = ImGui::GetItemRectMin();
            const ImVec2 max = ImGui::GetItemRectMax();
            const ImGuiCol background = ImGui::IsItemActive() ? ImGuiCol_ButtonActive : ImGui::IsItemHovered() ? ImGuiCol_ButtonHovered : ImGuiCol_Button;
            ImDrawList* drawList = ImGui::GetWindowDrawList();
            drawList->AddRectFilled( min, max, ImGui::GetColorU32( background ), style.FrameRounding );
            drawList->AddRect( min, max, ImGui::GetColorU32( ImGuiCol_Border ), style.FrameRounding );
            ImGui::RenderNavCursor( ImRect( min, max ), ImGui::GetItemID() );
            const F32 textTop = min.y + (size.y - titleSize.y - detailTextSize.y) * 0.5f;
            drawList->AddText( font, fontSize, ImVec2( min.x + (size.x - titleSize.x) * 0.5f, textTop ), ImGui::GetColorU32( ImGuiCol_Text ), title );
            drawList->AddText( font, detailSize, ImVec2( min.x + (size.x - detailTextSize.x) * 0.5f, textTop + titleSize.y ), ImGui::GetColorU32( ImGuiCol_TextDisabled ), detail );
            if ( !enabled )
            {
                ImGui::EndDisabled();
            }
            ItemTooltip( tooltip );
            return pressed;
        }

        // The red (off) / green (on) pill switch, with a play or pause glyph on the knob.
        bool PlayToggle( const bool playing, const F32 height )
        {
            const F32 width = height * 1.9f;
            const bool pressed = ImGui::InvisibleButton( "##SimulationPlayToggle", ImVec2( width, height ), ImGuiButtonFlags_EnableNav );
            const ImVec2 min = ImGui::GetItemRectMin();
            const F32 radius = height * 0.5f;
            const Util::ThemeColours::Palette& palette = Util::ThemeColours::Current();
            ImVec4 track = playing ? palette._playing : palette._danger;
            if ( ImGui::IsItemHovered() )
            {
                track = ImVec4( std::min( track.x * 1.15f, 1.f ), std::min( track.y * 1.15f, 1.f ), std::min( track.z * 1.15f, 1.f ), track.w );
            }

            ImDrawList* drawList = ImGui::GetWindowDrawList();
            drawList->AddRectFilled( min, ImVec2( min.x + width, min.y + height ), ImGui::GetColorU32( track ), radius );
            ImGui::RenderNavCursor( ImRect( min, ImVec2( min.x + width, min.y + height ) ), ImGui::GetItemID() );
            const ImVec2 knobCentre( playing ? min.x + width - radius : min.x + radius, min.y + radius );
            drawList->AddCircleFilled( knobCentre, radius - 2.f, ImGui::GetColorU32( ImVec4( 0.94f, 0.95f, 0.97f, 1.f ) ) );

            const char* glyph = playing ? ICON_FK_PAUSE : ICON_FK_PLAY;
            const F32 glyphSize = radius * 0.95f;
            const ImVec2 glyphExtent = ImGui::GetFont()->CalcTextSizeA( glyphSize, FLT_MAX, 0.f, glyph );
            drawList->AddText( ImGui::GetFont(), glyphSize, ImVec2( knobCentre.x - glyphExtent.x * 0.5f, knobCentre.y - glyphExtent.y * 0.5f ), ImGui::GetColorU32( track ), glyph );

            ItemTooltip( playing ? "Pause the simulation and keep its state" : "Play the simulation" );
            return pressed;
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

        // A transparent button with a coloured outline and label, for destructive actions.
        bool OutlineButton( const char* label, const ImVec4& colour, const bool enabled, const char* tooltip )
        {
            ImGui::PushStyleColor( ImGuiCol_Button, ImVec4( 0.f, 0.f, 0.f, 0.f ) );
            ImGui::PushStyleColor( ImGuiCol_ButtonHovered, WithAlpha( colour, 0.18f ) );
            ImGui::PushStyleColor( ImGuiCol_ButtonActive, WithAlpha( colour, 0.32f ) );
            ImGui::PushStyleColor( ImGuiCol_Border, colour );
            ImGui::PushStyleColor( ImGuiCol_Text, colour );
            ImGui::PushStyleVar( ImGuiStyleVar_FrameBorderSize, 1.f );
            if ( !enabled )
            {
                ImGui::BeginDisabled();
            }
            const bool pressed = ImGui::Button( label );
            if ( !enabled )
            {
                ImGui::EndDisabled();
            }
            ImGui::PopStyleVar();
            ImGui::PopStyleColor( 5 );
            ItemTooltip( tooltip );
            return pressed;
        }

        [[nodiscard]] const char* StateName( const SimulationState state ) noexcept
        {
            switch ( state )
            {
                case SimulationState::PLAYING: return "Playing";
                case SimulationState::PAUSED:  return "Paused";
                default: break;
            }
            return "Stopped";
        }

        [[nodiscard]] const ImVec4& StateColour( const SimulationState state ) noexcept
        {
            switch ( state )
            {
                case SimulationState::PLAYING: return Util::ThemeColours::Current()._playing;
                case SimulationState::PAUSED:  return Util::ThemeColours::Current()._paused;
                default: break;
            }
            return Util::ThemeColours::Current()._danger;
        }

        constexpr const char* g_resetPopupName = ICON_FK_EXCLAMATION_TRIANGLE " Reset simulation###ResetSimulation";
    }

    RenderTargetID SceneViewWindow::GameViewRenderTarget() noexcept
    {
        return RenderTargetNames::BACK_BUFFER;
    }

    void SceneViewWindow::drawInternal()
    {
        PROFILE_SCOPE_AUTO( Profiler::Category::GUI );

        const SimulationState simulationState = _parent.simulationState();
        const char* stateIcon = ICON_FK_STOP_CIRCLE;
        switch ( simulationState )
        {
            case SimulationState::PLAYING: stateIcon = ICON_FK_PLAY_CIRCLE;  break;
            case SimulationState::PAUSED:  stateIcon = ICON_FK_PAUSE_CIRCLE; break;
            default: break;
        }
        // Write the icon into the existing window name. operator+ builds a temporary string every frame.
        Util::StringFormatTo(_descriptor.name, "{}{}", stateIcon, _originalName.c_str());

        ToolbarRow( [this, simulationState]()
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

        const F32 toolbarStart = ImGui::GetCursorPosY();
        ToolbarRow( [this, simulationState]()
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
        ImGui::GetWindowDrawList()->AddRect( _imageMin + inset, _imageMax - inset, ImGui::GetColorU32( StateColour( simulationState ) ), 0.f, thickness );
    }

    void SceneViewWindow::drawSimulationToolbar( const SimulationState simulationState )
    {
        const Camera* effectiveCamera = Attorney::EditorSceneViewWindow::effectiveSceneViewCamera( _parent );

        const bool play = simulationState == SimulationState::PLAYING;
        const ImGuiStyle& style = ImGui::GetStyle();
        const F32 fontSize = ImGui::GetFontSize();
        F32 rowTop = ImGui::GetCursorPosY();
        const F32 rowHeight = fontSize * 1.78f + style.FramePadding.y * 1.2f;
        const F32 frameHeight = ImGui::GetFrameHeight();

        // The simulation advances in fixed ticks, whatever the presentation frame rate
        if (_stepSecondTicks != TICKS_PER_SECOND)
        {
            _stepSecondTicks = TICKS_PER_SECOND;
            _stepSecondDetail = Util::StringFormat("{} ticks", TICKS_PER_SECOND);
            _stepSecondTooltip = Util::StringFormat("Advance the simulation by one second ({} fixed simulation ticks). Available while paused or stopped.", TICKS_PER_SECOND);
        }

        ImGui::BeginGroup();
        GroupLabel("STEP", rowHeight);
        CentreOnRow(rowTop, rowHeight, rowHeight);
        if (TwoLineButton("##StepFrame", ICON_FK_STEP_FORWARD " +1 frame", "single step", !play, "Advance the simulation by one frame. Available while paused or stopped.", rowHeight))
        {
            Attorney::EditorSceneViewWindow::editorStepQueue(_parent, 1u);
        }
        ImGui::SameLine();
        CentreOnRow(rowTop, rowHeight, rowHeight);
        if (TwoLineButton("##StepSecond", ICON_FK_FAST_FORWARD " +1 s", _stepSecondDetail.c_str(), !play, _stepSecondTooltip.c_str(), rowHeight))
        {
            Attorney::EditorSceneViewWindow::editorStepQueue(_parent, TICKS_PER_SECOND);
        }
        ImGui::EndGroup();

        rowTop = AlignSection(_sectionWidths[to_base(Section::SIMULATION_CENTRE)], 0.5f);
        ImGui::BeginGroup();
        CentreOnRow(rowTop, rowHeight, frameHeight);
        if (PlayToggle(play, frameHeight))
        {
            _parent.setSimulationState(play ? SimulationState::PAUSED : SimulationState::PLAYING);
        }
        ImGui::SameLine();
        const F32 chipHeight = fontSize * 1.6f;
        CentreOnRow(rowTop, rowHeight, chipHeight);
        StateChip(StateName(simulationState), StateColour(simulationState), chipHeight);
        ImGui::EndGroup();
        _sectionWidths[to_base(Section::SIMULATION_CENTRE)] = ImGui::GetItemRectSize().x;

        constexpr size_t MAX_SHOWN_CHARACTERS = 28u;
        std::array<char, MAX_SHOWN_CHARACTERS + 4u> shownName{};
        const bool  hasCamera = effectiveCamera != nullptr && !effectiveCamera->resourceName().empty();
        const char* fullName  = hasCamera ? effectiveCamera->resourceName().c_str() : "No camera";
        const size_t length   = std::strlen( fullName );
        if ( length > MAX_SHOWN_CHARACTERS )
        {
            std::memcpy( shownName.data(), fullName, MAX_SHOWN_CHARACTERS - 3u );
            std::memcpy( shownName.data() + MAX_SHOWN_CHARACTERS - 3u, "...", 4u );
        }
        else
        {
            std::memcpy( shownName.data(), fullName, length + 1u );
        }

        rowTop = AlignSection( _sectionWidths[to_base( Section::SIMULATION_RIGHT )], 1.f );
        ImGui::BeginGroup();
        GroupLabel( "CAMERA", rowHeight );
        CentreOnRow( rowTop, rowHeight, chipHeight );
        const ImVec4& colour = hasCamera ? Util::ThemeColours::Current()._accent
                                         : ImGui::GetStyleColorVec4( ImGuiCol_TextDisabled );
        StateChip( shownName.data(), colour, chipHeight );
        ItemTooltip( fullName );
        ImGui::SameLine();
        CentreOnRow( rowTop, rowHeight, frameHeight );
        if (OutlineButton(ICON_FK_UNDO " Reset", Util::ThemeColours::Current()._danger, simulationState != SimulationState::STOPPED, "Stop the simulation and restore the supported scene state in place. Deleted nodes are not recreated. Editor changes are kept. The player camera returns to the pose captured at Play."))
        {
            _resetConfirmRequested = true;
            _resetSceneGUID = Attorney::EditorSceneViewWindow::activeSceneGUID(_parent);
        }
        ImGui::EndGroup();
        _sectionWidths[to_base(Section::SIMULATION_RIGHT)] = ImGui::GetItemRectSize().x;

        ImGui::SetCursorPosY(rowTop + rowHeight + style.ItemSpacing.y);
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
        GroupLabel("TOOLS", rowHeight);
        if (play)
        {
            ImGui::BeginDisabled();
        }
        constexpr std::array<const char*, 4> toolLabels{ ICON_FK_MOUSE_POINTER, ICON_FK_ARROWS, ICON_FK_REPEAT, ICON_FK_EXPAND };
        constexpr std::array<const char*, 4> toolTooltips{ "Select", "Translate", "Rotate", "Scale" };
        const I32 clickedTool = SegmentedButtons("##Tools", toolLabels, toolTooltips, activeTool + 1);
        if (clickedTool == 0)
        {
            Attorney::EditorSceneViewWindow::editorEnableGizmo(_parent, false);
            settings.currentAxisSelected = 0u;
        }
        else if (clickedTool > 0)
        {
            SelectTool(settings, clickedTool - 1);
            Attorney::EditorSceneViewWindow::editorEnableGizmo(_parent, true);
        }
        if (play)
        {
            ImGui::EndDisabled();
        }

        ImGui::SameLine(0.f, groupGap);
        GroupLabel("SPACE", rowHeight);
        if (transformLocked)
        {
            ImGui::BeginDisabled();
        }
        constexpr std::array<const char*, 2> spaceLabels{ "Local", "World" };
        constexpr std::array<const char*, 2> spaceTooltips{ "Transform along the node's own axes", "Transform along the world axes" };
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
            ImGui::TextColored(Util::ThemeColours::Current()._paused, ICON_FK_LOCK " Editing locked while playing");
        }
        ImGui::EndGroup();

        const F32 axisRowTop = AlignSection(_sectionWidths[to_base(Section::TRANSFORM_CENTRE)], 0.5f);
        ImGui::BeginGroup();
        GroupLabel("AXIS", rowHeight);
        if (transformLocked)
        {
            ImGui::BeginDisabled();
        }
        constexpr const char* axisTooltips[] = { "X axis only", "Y axis only", "Z axis only" };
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
        if (button(true, "All", "All axes"))
        {
            SelectAxis(settings, 0u);
        }
        PopSelectedStyle();

        SectionDivider(axisRowTop, rowHeight);
        ImGui::Checkbox("Snap", &settings.useSnap);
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
        GroupLabel( "VIEW", rowHeight );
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
            ? "Link position and orientation. The first player follows the editor while editing.\n"
              "During Play the editor follows gameplay. Reset turns Link off."
            : CopyTooltip( false, linkAccess, play );
        PushSelectedStyle( isLinked );
        if ( button( isLinked || canLink,
                     isLinked ? ICON_FK_LINK " Link###CameraLink" : ICON_FK_CHAIN_BROKEN " Link###CameraLink",
                     linkTooltip ) )
        {
            Attorney::EditorSceneViewWindow::SetCameraLinkEnabled( _parent, !isLinked );
        }
        PopSelectedStyle();
        ImGui::SameLine();
        if ( button( !play, ICON_FK_HOME, "Return the editor camera to the origin facing -Z" ) )
        {
            Attorney::EditorSceneViewWindow::setEditorCamLookAt( _parent, VECTOR3_ZERO, WORLD_Z_NEG_AXIS, WORLD_Y_AXIS );
        }

        SectionDivider(viewRowTop, rowHeight);
        const bool gridEnabled = _parent.infiniteGridEnabledScene();
        PushSelectedStyle(gridEnabled);
        if (button(true, ICON_FK_TH " Grid", "Toggle the editor XZ grid on/off.\nGrid sizing is controlled in the \"Editor options\" window (under \"File\" in the menu bar)"))
        {
            _parent.infiniteGridEnabledScene(!gridEnabled);
        }
        PopSelectedStyle();
        ImGui::EndGroup();
        _sectionWidths[to_base(Section::TRANSFORM_RIGHT)] = ImGui::GetItemRectSize().x;
    }

    void SceneViewWindow::drawResetDialog()
    {
        if (!_resetConfirmRequested)
        {
            return;
        }

        Util::OpenCenteredPopup(g_resetPopupName);

        if (ImGui::BeginPopupModal(g_resetPopupName, nullptr, ImGuiWindowFlags_AlwaysAutoResize))
        {
            ImGui::TextUnformatted("Restores the supported scene state in place.");
            ImGui::TextDisabled("Deleted nodes are not recreated. Editor changes are kept. The player camera returns to the pose captured at Play.");
            ImGui::Spacing();
            ImGui::Separator();
            ImGui::Spacing();

            const F32 buttonWidth = ImGui::GetFontSize() * 8.f;
            // A scene switch while the dialog is open cancels it, so Confirm can only reset the scene it was opened for
            bool close = ImGui::IsKeyPressed(ImGuiKey_Escape) ||
                         _resetSceneGUID != Attorney::EditorSceneViewWindow::activeSceneGUID(_parent);
            if (Util::CancelButton("Cancel", ImVec2(buttonWidth, 0)))
            {
                close = true;
            }
            ImGui::SetItemDefaultFocus();
            ImGui::SameLine();
            if (!close && Util::ConfirmButton(ICON_FK_UNDO " Reset", ImVec2(buttonWidth, 0)))
            {
                _parent.setSimulationState(SimulationState::STOPPED);
                close = true;
            }

            if (close)
            {
                ImGui::CloseCurrentPopup();
                _resetConfirmRequested = false;
            }
            ImGui::EndPopup();
        }
    }
} //namespace Divide
