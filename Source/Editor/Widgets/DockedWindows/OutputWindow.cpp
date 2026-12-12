// Copyright (c) 2026 DIVIDE-Studio

#include "Headers/OutputWindow.h"
#include "Editor/Headers/Editor.h"
#include "Editor/Headers/OutputLogQueue.h"
#include "Editor/Headers/Utils.h"

#include <imgui_internal.h>
#include <IconsForkAwesome.h>

namespace Divide
{
    constexpr U16 g_maxLogEntries = 1024u;
    static_assert(g_maxLogEntries == OutputLogQueue::CAPACITY);
    static U16 g_logEntries = 256;

    static size_t g_writeIndex = 0u;
    static vector<OutputLogQueue::Entry> g_log;
    static OutputLogQueue g_pendingLog;

    namespace 
    {
        void PrintColouredText(const string& text, const ImVec4& colour)
        {
            ImGui::PushStyleColor( ImGuiCol_Text, colour );
            ImGui::TextUnformatted( text.c_str(), text.c_str() + text.length() );
            ImGui::PopStyleColor();
        }
    }

    OutputWindow::OutputWindow( Editor& parent, const Descriptor& descriptor )
        : DockedWindow( parent, descriptor ),
        _inputBuf{}
    {
        memset( _inputBuf, 0, sizeof _inputBuf );

        g_writeIndex = 0u;
        g_pendingLog.clear();
        g_log.resize( g_maxLogEntries );
        _consoleCallbackIndex = Console::BindConsoleOutput( []( const Console::OutputEntry& entry )
                                                            {
                                                                PrintText( entry );
                                                            } );
    }

    OutputWindow::~OutputWindow()
    {
        DIVIDE_EXPECTED_CALL( Console::UnbindConsoleOutput( _consoleCallbackIndex ) );

        clearLog();
    }


    void OutputWindow::clearLog()
    {
        g_pendingLog.clear();
        for ( auto& entry : g_log)
        {
            entry._text.clear();
            entry._type = Console::EntryType::INFO;
        }

        g_writeIndex = 0u;
        _scrollToBottom = true;
    }

    void OutputWindow::backgroundUpdateInternal()
    {
        if ( g_pendingLog.drain( []( const OutputLogQueue::Entry& entry )
        {
            g_log[g_writeIndex++ % g_maxLogEntries] = entry;
        } ) > 0u )
        {
            _scrollToButtomReset = true;
        }
    }

    void OutputWindow::drawInternal()
    {
        PROFILE_SCOPE_AUTO( Profiler::Category::GUI );

        // The window is not drawn while hidden behind another tab or collapsed. When it shows again, jump to the newest lines.
        const I32 frame = ImGui::GetFrameCount();
        if ( _lastDrawnFrame < 0 || frame - _lastDrawnFrame > 1 )
        {
            _scrollToButtomReset = true;
        }
        _lastDrawnFrame = frame;

        static bool infoFlag = true;
        static bool warningFlag = true;
        static bool errorFlag = true;

        ImGui::PushStyleColor( ImGuiCol_ChildBg, ImGui::GetStyleColorVec4( ImGuiCol_FrameBg ) );
        {
            bool tooltip = false;
            ImGui::Text( ICON_FK_SEARCH ); tooltip = tooltip || ImGui::IsItemHovered();
            ImGui::SameLine();
            ImGui::PushStyleVar( ImGuiStyleVar_FramePadding, ImVec2( 0, 0 ) );
            _filter.Draw( "##Filter", 180 ); tooltip = tooltip || ImGui::IsItemHovered();
            if ( tooltip )
            {
                ImGui::SetTooltip( "Search/Filter (\"incl,-excl\") (\"error\")" );
            }
            ImGui::SameLine(0.f, 30.f);
            ImGui::Text( "Max log entries: ");
            ImGui::SameLine();
            ImGui::SetNextItemWidth( 100 );
            U16 logSize = g_logEntries;
            ImGui::InputScalar( "##MaxLogEntries", ImGuiDataType_U16, &logSize, nullptr, nullptr, nullptr );
            if ( ImGui::IsItemDeactivatedAfterEdit() && logSize != g_logEntries)
            {
                g_logEntries = CLAMPED<U16>( logSize, 1u, g_maxLogEntries );
            }
            ImGui::SameLine();
            if ( ImGui::Checkbox( "Info", &infoFlag ) )
            {
                _scrollToButtomReset = true;
            }
            ImGui::SameLine();
            if ( ImGui::Checkbox( "Warning", &warningFlag ) )
            {
                _scrollToButtomReset = true;
            }
            ImGui::SameLine();
            if ( ImGui::Checkbox( "Error", &errorFlag ) )
            {
                _scrollToButtomReset = true;
            }
        }
        ImGui::PopStyleVar();
        ImGuiWindow* window = ImGui::GetCurrentWindow();
        {
            const ImGuiStyle& style = ImGui::GetStyle();
            const F32 buttonsWidth = ImGui::CalcTextSize( "Clear" ).x + ImGui::CalcTextSize( "Copy" ).x + style.FramePadding.x * 4.f + style.ItemSpacing.x;
            const F32 rightEdge = window->ContentRegionRect.Max.x - window->Pos.x;
            const F32 prevItemRight = ImGui::GetItemRectMax().x - window->Pos.x;
            if ( rightEdge - buttonsWidth > prevItemRight + style.ItemSpacing.x )
            {
                ImGui::SameLine( rightEdge - buttonsWidth );
            }
            else
            {
                ImGui::SameLine();
            }
        }
        if ( ImGui::SmallButton( "Clear" ) )
        {
            clearLog();
        }
        ImGui::SameLine();
        const bool copy_to_clipboard = ImGui::SmallButton( "Copy" );
        ImGui::Separator();

        ImGui::BeginChild( "ScrollingRegion", ImVec2( 0, -ImGui::GetFrameHeightWithSpacing() ), false, ImGuiWindowFlags_HorizontalScrollbar );
        if ( ImGui::BeginPopupContextWindow() )
        {
            if ( ImGui::Selectable( "Clear" ) )
            {
                clearLog();
            }
            ImGui::EndPopup();
        }

        const Util::ThemeColours::Palette& theme = Util::ThemeColours::Current();
        const ImVec4 colours[] = {
            ImGui::GetStyleColorVec4( ImGuiCol_Text ),
            theme._paused,
            theme._danger,
            theme._accent
        };

        size_t readIndex = 0u;
        size_t writeIndex = g_writeIndex;
        if ( writeIndex >= g_logEntries )
        {
            readIndex = writeIndex - g_logEntries;
        }
        else
        {
            size_t remainder = g_logEntries - writeIndex;
            readIndex = g_maxLogEntries - remainder;
        }

        ImGui::PushStyleVar( ImGuiStyleVar_ItemSpacing, ImVec2( 4, 1 ) ); // Tighten spacing

        if ( copy_to_clipboard )
        {
            ImGui::LogToClipboard();
        }
        {
            PROFILE_SCOPE( "Print Scrolling region ", Profiler::Category::GUI );

            Console::EntryType previousType = Console::EntryType::COUNT;

            static string output="";

            output.resize(0);

            for ( U16 i = 0u; i < g_logEntries; ++i )
            {
                const OutputLogQueue::Entry& message = g_log[(readIndex + i) % g_maxLogEntries];
                const char* msgBegin = message._text.c_str();
                const char* msgEnd = message._text.c_str() + message._text.length();

                if ( !_filter.PassFilter( msgBegin, msgEnd ) ) [[unlikely]]
                {
                    continue;
                }
                switch (message._type)
                {
                    default:
                    case Console::EntryType::COUNT: 
                        DIVIDE_UNEXPECTED_CALL();

                    case Console::EntryType::INFO:
                    case Console::EntryType::COMMAND:
                    {
                        if ( !infoFlag )
                        {
                            continue;
                        }
                    } break;
                    case Console::EntryType::WARNING:
                    {
                        if ( !warningFlag )
                        {
                            continue;
                        }
                    } break;
                    case Console::EntryType::ERR:
                    {
                        if ( !errorFlag)
                        {
                            continue;
                        }
                    } break;
                };

                if ( previousType != message._type )
                {
                    if ( !output.empty() )
                    {
                        PrintColouredText(output, colours[to_U8( previousType )]);
                        output.resize(0);
                    }
                    previousType = message._type;
                }

                output.append( message._text.c_str(), message._text.length() );
                output.append( "\n" );
            }

            if ( !output.empty() )
            {
                PrintColouredText( output, colours[to_U8( previousType )] );
            }
        }


        if ( _scrollToBottom && _scrollToButtomReset )
        {
            ImGui::SetScrollHereY( 1.f );
            _scrollToButtomReset = false;
        }

        if ( copy_to_clipboard )
        {
            ImGui::LogFinish();
        }

        ImGui::PopStyleVar();
        ImGui::EndChild();
        ImGui::Separator();

        ImGui::Text( "Input:" ); ImGui::SameLine();
        if ( ImGui::InputText( "##Input:",
                               _inputBuf,
                               IM_ARRAYSIZE( _inputBuf ),
                               ImGuiInputTextFlags_EnterReturnsTrue | ImGuiInputTextFlags_CallbackCompletion | ImGuiInputTextFlags_CallbackHistory,
                               []( ImGuiInputTextCallbackData* data ) noexcept
                               {
                                   const OutputWindow* console = static_cast<OutputWindow*>(data->UserData);
                                   return console->TextEditCallback( data );
                               },
                               (void*)this ) )
        {
            char* input_end = _inputBuf + strlen( _inputBuf );
            while ( input_end > _inputBuf && input_end[-1] == ' ' )
            {
                input_end--;
            }
            *input_end = 0;

            if ( _inputBuf[0] )
            {
                executeCommand( _inputBuf );
            }
            strcpy( _inputBuf, "" );
        }
        {
            bool tooltip = false;
            const ImGuiStyle& style = ImGui::GetStyle();
            const F32 autoScrollWidth = ImGui::CalcTextSize( ICON_FK_ARROW_CIRCLE_DOWN ).x + ImGui::GetFrameHeight() + style.ItemSpacing.x;
            const F32 rightEdge = window->ContentRegionRect.Max.x - window->Pos.x;
            const F32 prevItemRight = ImGui::GetItemRectMax().x - window->Pos.x;
            if ( rightEdge - autoScrollWidth > prevItemRight + style.ItemSpacing.x )
            {
                ImGui::SameLine( rightEdge - autoScrollWidth );
            }
            else
            {
                ImGui::SameLine();
            }
            ImGui::Text( ICON_FK_ARROW_CIRCLE_DOWN ); tooltip = tooltip || ImGui::IsItemHovered();
            ImGui::SameLine();
            ImGui::PushID( ICON_FK_ARROW_CIRCLE_DOWN"_ID" );
            ImGui::Checkbox( "", &_scrollToBottom ); tooltip = tooltip || ImGui::IsItemHovered();
            ImGui::PopID();
            if ( tooltip )
            {
                ImGui::SetTooltip( "Auto-scroll to bottom" );
            }
        }
        // Demonstrate keeping auto focus on the input box
        if ( ImGui::IsItemHovered() || 
            (ImGui::IsWindowFocused( ImGuiFocusedFlags_RootAndChildWindows ) && !ImGui::IsAnyItemActive() && !ImGui::IsMouseClicked( 0 )) )
        {
            ImGui::SetKeyboardFocusHere( -1 ); // Auto focus previous widget
        }
        ImGui::PopStyleColor();
    }

    void OutputWindow::PrintText( const Console::OutputEntry& entry )
    {
        g_pendingLog.push(entry);
    }

    void OutputWindow::executeCommand( const char* command_line )
    {
        PrintText(
            {
                Util::StringFormat( "# {}\n", command_line ).c_str(),
                Console::EntryType::COMMAND
            }
        );
        _scrollToButtomReset = true;
    }

    I32 OutputWindow::TextEditCallback( const ImGuiInputTextCallbackData* data ) noexcept
    {
        switch ( data->EventFlag )
        {
            case ImGuiInputTextFlags_CallbackCompletion:
            case ImGuiInputTextFlags_CallbackHistory:
            default: break;
        }

        return -1;
    }

} //namespace Divide
