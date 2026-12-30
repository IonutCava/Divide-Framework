// Copyright (c) 2026 DIVIDE-Studio

#include "Headers/OutputWindow.h"
#include "Utility/Headers/Localization.h"
#include "Editor/Headers/Editor.h"
#include "Editor/Headers/Utils.h"

#include <imgui_internal.h>
#include <IconsForkAwesome.h>

namespace Divide
{
    constexpr U16 g_maxLogEntries = OutputLogQueue::CAPACITY;

    namespace 
    {
        size_t SeverityIndex( const Console::EntryType type ) noexcept
        {
            switch ( type )
            {
                case Console::EntryType::INFO:
                case Console::EntryType::COMMAND: return 0u;
                case Console::EntryType::WARNING: return 1u;
                case Console::EntryType::ERR: return 2u;
                default: DIVIDE_UNEXPECTED_CALL();
            }
        }

        void PrintColouredText(const string& text, const ImVec4& colour)
        {
            // The batch separator is not an extra display row; keep deliberate blank lines intact.
            const char* end = text.c_str() + text.length();
            if ( end > text.c_str() && end[-1] == '\n' )
            {
                --end;
                if ( end > text.c_str() && end[-1] == '\r' )
                {
                    --end;
                }
            }
            ImGui::PushStyleColor( ImGuiCol_Text, colour );
            ImGui::TextUnformatted( text.c_str(), end );
            ImGui::PopStyleColor();
        }
    }

    OutputWindow::OutputWindow( Editor& parent, const Descriptor& descriptor )
        : DockedWindow( parent, descriptor ),
        _log( g_maxLogEntries )
    {
        _output.reserve( g_maxLogEntries * (OutputLogQueue::MAX_TEXT_LENGTH + 1u) );
        _consoleCallbackIndex = Console::BindConsoleOutput( [this]( const Console::OutputEntry& entry )
                                                            {
                                                                PrintText( entry );
                                                            } );
    }

    OutputWindow::~OutputWindow()
    {
        DIVIDE_EXPECTED_CALL( Console::UnbindConsoleOutput( _consoleCallbackIndex ) );
    }

    size_t OutputWindow::displayEntryCount() const noexcept
    {
        return std::min( _retainedEntries, size_t{ _logEntries } );
    }

    size_t OutputWindow::displayReadIndex() const noexcept
    {
        return (_writeIndex + g_maxLogEntries - displayEntryCount()) % g_maxLogEntries;
    }

    bool OutputWindow::passesFilters( const OutputLogQueue::Entry& entry ) const
    {
        const char* begin = entry._text.c_str();
        return _severityEnabled[SeverityIndex( entry._type )] && _filter.PassFilter( begin, begin + entry._text.length() );
    }

    void OutputWindow::clearLog()
    {
        _pendingLog.clear();
        _writeIndex = 0u;
        _retainedEntries = 0u;
        _expiredRows = 0u;
        _severityCounts.fill( 0u );
        _output.clear();
        _autoScroll = true;
        _scrollToBottom = true;
        _newEntries = false;
    }

    void OutputWindow::backgroundUpdateInternal()
    {
        if ( _pendingLog.drain( [this]( const OutputLogQueue::Entry& entry )
        {
            if ( _retainedEntries >= _logEntries )
            {
                const OutputLogQueue::Entry& expired = _log[displayReadIndex()];
                --_severityCounts[SeverityIndex( expired._type )];
                if ( _rowHeight > 0.f && passesFilters( expired ) )
                {
                    const auto& text = expired._text;
                    _expiredRows += to_size( std::count( text.begin(), text.end(), '\n' ) );
                    if ( text.empty() || text.back() != '\n' )
                    {
                        ++_expiredRows;
                    }
                }
            }
            _log[_writeIndex] = entry;
            _writeIndex = (_writeIndex + 1u) % g_maxLogEntries;
            _retainedEntries = std::min( _retainedEntries + 1u, size_t{ g_maxLogEntries } );
            ++_severityCounts[SeverityIndex( entry._type )];
        } ) > 0u )
        {
            _newEntries = true;
        }
    }

    void OutputWindow::drawInternal()
    {
        PROFILE_SCOPE_AUTO( Profiler::Category::GUI );

        // The window is not drawn while hidden behind another tab or collapsed. When it shows again, jump to the newest lines.
        const I32 frame = ImGui::GetFrameCount();
        if ( _lastDrawnFrame < 0 || frame - _lastDrawnFrame > 1 )
        {
            _scrollToBottom = true;
        }
        _lastDrawnFrame = frame;

        ImGui::PushStyleColor( ImGuiCol_ChildBg, ImGui::GetStyleColorVec4( ImGuiCol_FrameBg ) );
        {
            bool tooltip = false;
            ImGui::Text( ICON_FK_SEARCH ); tooltip = tooltip || ImGui::IsItemHovered();
            ImGui::SameLine();
            ImGui::PushStyleVar( ImGuiStyleVar_FramePadding, ImVec2( 0, 0 ) );
            Util::DrawTextFilter( _filter, "##Filter", 180.f ); tooltip = tooltip || ImGui::IsItemHovered();
            if ( tooltip )
            {
                ImGui::SetTooltip( "%s", LOCALE_TEXT( "EDITOR_OUTPUT_TOOLTIP_FILTER" ) );
            }
            ImGui::SameLine(0.f, 30.f);
            ImGui::TextUnformatted( LOCALE_TEXT( "EDITOR_OUTPUT_MAX_LOG_ENTRIES" ) );
            ImGui::SameLine();
            ImGui::SetNextItemWidth( 100 );
            U16 logSize = _logEntries;
            Util::InputScalar( "##MaxLogEntries", ImGuiDataType_U16, &logSize, nullptr, nullptr, nullptr );
            if ( ImGui::IsItemDeactivatedAfterEdit() && logSize != _logEntries)
            {
                _logEntries = CLAMPED<U16>( logSize, 1u, g_maxLogEntries );
                _severityCounts.fill( 0u );
                const size_t readIndex = displayReadIndex();
                for ( size_t i = 0u; i < displayEntryCount(); ++i )
                {
                    ++_severityCounts[SeverityIndex( _log[(readIndex + i) % g_maxLogEntries]._type )];
                }
                _scrollToBottom = true;
            }
        }
        ImGui::PopStyleVar();
        ImGuiWindow* window = ImGui::GetCurrentWindow();
        const char* clearLabel = LOCALE_TEXT( "EDITOR_COMMON_CLEAR" );
        const char* copyLabel = LOCALE_TEXT( "EDITOR_COMMON_COPY" );
        {
            const ImGuiStyle& style = ImGui::GetStyle();
            const F32 buttonsWidth = ImGui::CalcTextSize( clearLabel ).x + ImGui::CalcTextSize( copyLabel ).x + style.FramePadding.x * 4.f + style.ItemSpacing.x;
            const F32 rightEdge = window->ContentRegionRect.Max.x - window->Pos.x;
            const F32 prevItemRight = ImGui::GetItemRectMax().x - window->Pos.x;
            if ( rightEdge - buttonsWidth > prevItemRight + style.ItemSpacing.x )
            {
                ImGui::SameLine();
            }
        }
        if ( ImGui::SmallButton( clearLabel ) )
        {
            clearLog();
        }
        ImGui::SameLine();
        const bool copy_to_clipboard = ImGui::SmallButton( copyLabel );
        ImGui::PushStyleVar( ImGuiStyleVar_FramePadding, ImVec2( 0, 0 ) );
        const auto startToolbarItem = [window]( const F32 width )
        {
            if ( ImGui::GetItemRectMax().x + ImGui::GetStyle().ItemSpacing.x + width <= window->ContentRegionRect.Max.x )
            {
                ImGui::SameLine();
            }
        };
        const auto drawSeverityFilter = [this, &startToolbarItem]( const char* displayName, const char* stableID, const size_t index )
        {
            char label[64];
            ImFormatString( label, IM_ARRAYSIZE( label ), "%s (%zu)###%s", displayName, _severityCounts[index], stableID );
            startToolbarItem( ImGui::GetFrameHeight() + ImGui::GetStyle().ItemInnerSpacing.x + ImGui::CalcTextSize( label ).x );
            if ( ImGui::Checkbox( label, &_severityEnabled[index] ) )
            {
                _scrollToBottom = true;
            }
            if ( ImGui::IsItemHovered() )
            {
                ImGui::SetTooltip( "%s", LOCALE_TEXT( "EDITOR_OUTPUT_TOOLTIP_SEVERITY" ) );
            }
        };
        drawSeverityFilter( LOCALE_TEXT( "EDITOR_OUTPUT_INFO" ), "Info", 0u );
        drawSeverityFilter( LOCALE_TEXT( "EDITOR_OUTPUT_WARNING" ), "Warning", 1u );
        drawSeverityFilter( LOCALE_TEXT( "EDITOR_OUTPUT_ERROR" ), "Error", 2u );
        const char* autoScrollLabel = LOCALE_TEXT( "EDITOR_OUTPUT_AUTO_SCROLL" );
        startToolbarItem( ImGui::GetFrameHeight() + ImGui::GetStyle().ItemInnerSpacing.x + ImGui::CalcTextSize( autoScrollLabel ).x );
        if ( ImGui::Checkbox( autoScrollLabel, &_autoScroll ) )
        {
            _scrollToBottom = _autoScroll;
        }
        ImGui::PopStyleVar();
        ImGui::Separator();

        // Apply the offset before BeginChild so continuous output never jumps for one frame.
        if ( _expiredRows > 0u && !_scrollToBottom )
        {
            const ImGuiWindow* region = ImGui::FindWindowByID( _scrollingRegion );
            if ( region != nullptr && region->ScrollTarget.y == FLT_MAX )
            {
                ImGui::SetNextWindowScroll( ImVec2( -1.f, std::max( 0.f, region->Scroll.y - _rowHeight * to_F32( _expiredRows ) ) ) );
            }
        }
        _expiredRows = 0u;
        ImGui::BeginChild( "ScrollingRegion", ImVec2( 0.f, 0.f ), false, ImGuiWindowFlags_HorizontalScrollbar );
        _scrollingRegion = ImGui::GetCurrentWindow()->ID;
        if ( ImGui::BeginPopupContextWindow() )
        {
            if ( ImGui::Selectable( clearLabel ) )
            {
                clearLog();
            }
            ImGui::EndPopup();
        }

        ImFontAtlas* atlas = ImGui::GetIO().Fonts;
        // Standalone contexts may only have a default font. Never use another context's atlas.
        ImGui::PushFont( atlas->Fonts.Size > LOG_FONT_INDEX ? atlas->Fonts[LOG_FONT_INDEX] : ImGui::GetFont(), 0.f );

        const Util::ThemeColours::Palette& theme = Util::ThemeColours::Current();
        const ImVec4 colours[] = {
            ImGui::GetStyleColorVec4( ImGuiCol_Text ),
            theme._paused,
            theme._danger,
            theme._accent
        };

        const size_t readIndex = displayReadIndex();
        const size_t entryCount = displayEntryCount();
        ImGui::PushStyleVar( ImGuiStyleVar_ItemSpacing, ImVec2( ImGui::GetStyle().ItemSpacing.x, 0.f ) );

        if ( copy_to_clipboard )
        {
            ImGui::LogToClipboard();
        }
        {
            PROFILE_SCOPE( "Print Scrolling region ", Profiler::Category::GUI );

            Console::EntryType previousType = Console::EntryType::COUNT;

            _output.clear();

            for ( size_t i = 0u; i < entryCount; ++i )
            {
                const OutputLogQueue::Entry& message = _log[(readIndex + i) % g_maxLogEntries];
                if ( !passesFilters( message ) ) [[unlikely]]
                {
                    continue;
                }

                if ( previousType != message._type )
                {
                    if ( !_output.empty() )
                    {
                        PrintColouredText( _output, colours[to_U8( previousType )] );
                        _output.clear();
                    }
                    previousType = message._type;
                }

                _output.append( message._text.c_str(), message._text.length() );
                if ( message._text.empty() || message._text.back() != '\n' )
                {
                    _output.push_back( '\n' );
                }
            }

            if ( !_output.empty() )
            {
                PrintColouredText( _output, colours[to_U8( previousType )] );
            }
        }


        const bool following = _autoScroll && (_scrollToBottom || ImGui::GetScrollY() >= ImGui::GetScrollMaxY());
        _rowHeight = following ? 0.f : ImGui::GetTextLineHeight();
        if ( following && (_scrollToBottom || _newEntries) )
        {
            ImGui::SetScrollHereY( 1.f );
        }
        _scrollToBottom = false;
        _newEntries = false;

        if ( copy_to_clipboard )
        {
            ImGui::LogFinish();
        }

        ImGui::PopStyleVar();
        ImGui::PopFont();
        ImGui::EndChild();
        ImGui::PopStyleColor();
    }

    void OutputWindow::PrintText( const Console::OutputEntry& entry )
    {
        _pendingLog.push(entry);
    }

} //namespace Divide
