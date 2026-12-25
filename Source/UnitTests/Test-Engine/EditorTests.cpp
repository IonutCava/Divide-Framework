// Copyright (c) 2026 DIVIDE-Studio

#include "UnitTests/unitTestCommon.h"
#include "UnitTests/Test-Engine/AllocationTrackerTestAccess.h"
#include "UnitTests/Test-Engine/KernelTestAccess.h"
#include "Core/Headers/Application.h"
#include "Core/Headers/Kernel.h"
#include "Core/Headers/PlatformContext.h"
#include "Platform/File/Headers/FileManagement.h"
#include "Editor/Headers/Editor.h"
#include "Editor/Headers/FieldEditStarts.h"
#include "Editor/Headers/GizmoSelectionRefresh.h"
#include "Editor/Headers/OutputLogQueue.h"
#include "Editor/Headers/Utils.h"
#include "Editor/Widgets/DockedWindows/Headers/OutputWindow.h"
#include "Editor/Widgets/Headers/MenuBar.h"
#include "ECS/Components/Headers/EditorComponent.h"
#include "Rendering/Camera/Headers/Camera.h"

#include <charconv>
#include <imgui_internal.h>

namespace Divide
{
    TEST_CASE( "Editor frame timings respect the FPS cap and pacing tolerance", "[editor][timing][render_smoke]" )
    {
        ImGuiContext* previousGui = ImGui::GetCurrentContext();
        ImGuiContext* gui = ImGui::CreateContext();
        SCOPE_EXIT
        {
            ImGui::DestroyContext( gui );
            ImGui::SetCurrentContext( previousGui );
        };
        REQUIRE( gui != nullptr );
        ImGui::SetCurrentContext( gui );
        ImGui::GetIO().IniFilename = nullptr;

        const auto checkColour = []( const ImVec4& actual, const ImVec4& expected )
        {
            CHECK( actual.x == Catch::Approx( expected.x ) );
            CHECK( actual.y == Catch::Approx( expected.y ) );
            CHECK( actual.z == Catch::Approx( expected.z ) );
            CHECK( actual.w == Catch::Approx( expected.w ) );
        };

        constexpr std::array<I32, 2> themes{ EditorTheme::DIVIDE_LIGHT, EditorTheme::DIVIDE_DARK };
        for ( const I32 theme : themes )
        {
            CAPTURE( theme );
            Util::ApplyEditorTheme( theme );
            const Util::ThemeColours::Palette& palette = Util::ThemeColours::Current();

            constexpr std::array<I16, 5> limits{ 10, 30, 60, 144, 320 };
            for ( const I16 limit : limits )
            {
                CAPTURE( limit );
                const F32 budgetMS = 1000.f / to_F32( limit );
                checkColour( MenuBar::FrameTimingColour( 0.f, limit ), palette._playing );
                checkColour( MenuBar::FrameTimingColour( budgetMS * 0.5f, limit ), palette._playing );
                checkColour( MenuBar::FrameTimingColour( budgetMS, limit ), palette._playing );
                checkColour( MenuBar::FrameTimingColour( budgetMS * 1.02f, limit ), palette._playing );
                checkColour( MenuBar::FrameTimingColour( budgetMS * 1.0201f, limit ), palette._paused );
                checkColour( MenuBar::FrameTimingColour( budgetMS * 1.249f, limit ), palette._paused );
                checkColour( MenuBar::FrameTimingColour( budgetMS * 1.25f, limit ), palette._danger );
                checkColour( MenuBar::FrameTimingColour( budgetMS * 2.f, limit ), palette._danger );
            }

            constexpr F32 targetBudgetMS = 1000.f / Config::TARGET_FRAME_RATE;
            constexpr std::array<F32, 6> fractions{ 0.f, 0.5f, 0.6f, 0.75f, 1.f, 2.f };
            for ( const F32 fraction : fractions )
            {
                CAPTURE( fraction );
                const F32 elapsedMS = targetBudgetMS * fraction;
                const ImVec4 expected = Util::BudgetColour( elapsedMS, targetBudgetMS );
                checkColour( MenuBar::FrameTimingColour( elapsedMS, 0 ), expected );
                checkColour( MenuBar::FrameTimingColour( elapsedMS, -1 ), expected );
            }
        }
    }

    TEST_CASE( "Only the System editor theme follows the OS appearance", "[editor][render_smoke]" )
    {
        CHECK( EditorTheme::Resolve( EditorTheme::SYSTEM, SDL_SYSTEM_THEME_LIGHT ) == EditorTheme::DIVIDE_LIGHT );
        CHECK( EditorTheme::Resolve( EditorTheme::SYSTEM, SDL_SYSTEM_THEME_DARK ) == EditorTheme::DIVIDE_DARK );
        CHECK( EditorTheme::Resolve( EditorTheme::SYSTEM, SDL_SYSTEM_THEME_UNKNOWN ) == EditorTheme::DIVIDE_DARK );
        CHECK( EditorTheme::Resolve( EditorTheme::DIVIDE_DARK, SDL_SYSTEM_THEME_LIGHT ) == EditorTheme::DIVIDE_DARK );
        CHECK( EditorTheme::Resolve( EditorTheme::DIVIDE_LIGHT, SDL_SYSTEM_THEME_DARK ) == EditorTheme::DIVIDE_LIGHT );
        CHECK( EditorTheme::Resolve( -1, SDL_SYSTEM_THEME_LIGHT ) == EditorTheme::DIVIDE_LIGHT );
        CHECK( EditorTheme::Resolve( EditorTheme::COUNT, SDL_SYSTEM_THEME_DARK ) == EditorTheme::DIVIDE_DARK );
    }

    TEST_CASE( "Editor settings recognise only Light, Dark and System", "[editor][render_smoke]" )
    {
        CHECK( EditorTheme::FromName( "Light" ) == EditorTheme::DIVIDE_LIGHT );
        CHECK( EditorTheme::FromName( "Dark" ) == EditorTheme::DIVIDE_DARK );
        CHECK( EditorTheme::FromName( "System" ) == EditorTheme::SYSTEM );
        CHECK( EditorTheme::FromName( "Dracula" ) == EditorTheme::SYSTEM );
        CHECK( EditorTheme::FromName( "" ) == EditorTheme::SYSTEM );
        CHECK( EditorTheme::FromName( "2" ) == EditorTheme::SYSTEM );
        CHECK( EditorTheme::FromName( "99" ) == EditorTheme::SYSTEM );
    }

    TEST_CASE( "Property field edits that overlap within a frame each undo to their own start", "[editor]" )
    {
        constexpr I64        owner = 7;
        FieldEditStarts<I32> starts;
        CHECK( starts.update( 10, owner, 1u, 0u, false ) == nullptr );

        // Focus moves to a field drawn earlier: it activates before the field it left reports its deactivation
        CHECK( starts.update( 20, owner, 2u, 0u, false ) == nullptr );
        const I32* first = starts.update( 25, owner, 0u, 1u, false );
        REQUIRE( first != nullptr );
        CHECK( *first == 10 );

        // Focus moves between components of one field: one call ends the old edit and begins the next
        const I32* second = starts.update( 30, owner, 3u, 2u, false );
        REQUIRE( second != nullptr );
        CHECK( *second == 20 );
        const I32* third = starts.update( 35, owner, 0u, 3u, false );
        REQUIRE( third != nullptr );
        CHECK( *third == 30 );
        CHECK( starts.update( 35, owner, 0u, 3u, false ) == nullptr );

        // Focus moves to a field drawn later: the left field reports its deactivation first
        CHECK( starts.update( 40, owner, 4u, 0u, false ) == nullptr );
        const I32* fourth = starts.update( 45, owner, 0u, 4u, false );
        REQUIRE( fourth != nullptr );
        CHECK( *fourth == 40 );
        CHECK( starts.update( 50, owner, 5u, 0u, false ) == nullptr );
        const I32* fifth = starts.update( 55, owner, 0u, 5u, false );
        REQUIRE( fifth != nullptr );
        CHECK( *fifth == 50 );
    }

    TEST_CASE( "A property field revisited without an edit undoes to its latest start", "[editor]" )
    {
        constexpr I64        owner = 7;
        FieldEditStarts<I32> starts;
        CHECK( starts.update( 10, owner, 1u, 0u, false ) == nullptr );
        CHECK( starts.update( 15, owner, 1u, 0u, false ) == nullptr );
        const I32* start = starts.update( 18, owner, 0u, 1u, false );
        REQUIRE( start != nullptr );
        CHECK( *start == 15 );
    }

    TEST_CASE( "Property field edit starts belong to their node and end on Play", "[editor]" )
    {
        FieldEditStarts<I32> starts;
        CHECK( starts.update( 10, 7, 1u, 0u, false ) == nullptr );
        CHECK( starts.update( 12, 8, 0u, 1u, false ) == nullptr );

        CHECK( starts.update( 10, 7, 1u, 0u, false ) == nullptr );
        starts.clear();
        CHECK( starts.update( 12, 7, 0u, 1u, false ) == nullptr );
    }

    TEST_CASE( "A property reset with no open edit starts from the current values", "[editor]" )
    {
        FieldEditStarts<I32> starts;
        const I32*           start = starts.update( 4, 7, 0u, 0u, true );
        REQUIRE( start != nullptr );
        CHECK( *start == 4 );
    }

    TEST_CASE( "Spatial changes coalesce until the gizmo is idle", "[editor][threading][render_smoke]" )
    {
        GizmoSelectionRefresh refresh;
        CHECK_FALSE( refresh.pending() );
        CHECK_FALSE( refresh.consumeIfIdle( false ) );

        refresh.request();
        refresh.request();
        CHECK( refresh.pending() );
        CHECK_FALSE( refresh.consumeIfIdle( true ) );
        CHECK( refresh.pending() );
        CHECK( refresh.consumeIfIdle( false ) );
        CHECK_FALSE( refresh.pending() );
        CHECK_FALSE( refresh.consumeIfIdle( false ) );

        refresh.request();
        CHECK( refresh.consumeIfIdle( false ) );
    }

    TEST_CASE( "Concurrent spatial notifications request one gizmo refresh", "[editor][threading][render_smoke]" )
    {
        GizmoSelectionRefresh refresh;
        std::array<std::thread, 4> producers;
        for ( std::thread& producer : producers )
        {
            producer = std::thread( [&refresh]
            {
                for ( U32 i = 0u; i < 1000u; ++i )
                {
                    refresh.request();
                }
            } );
        }
        for ( std::thread& producer : producers )
        {
            producer.join();
        }

        CHECK( refresh.pending() );
        CHECK( refresh.consumeIfIdle( false ) );
        CHECK_FALSE( refresh.consumeIfIdle( false ) );
    }

    TEST_CASE( "Editor output retains the newest pending entries and clears atomically", "[editor][console][threading][render_smoke]" )
    {
        OutputLogQueue queue;
        constexpr size_t overflow = 5u;
        for (size_t i = 0u; i < OutputLogQueue::CAPACITY + overflow; ++i)
        {
            queue.push({Util::StringFormat<string>("entry-{}", i), Console::EntryType::INFO});
        }

        vector<string> received;
        CHECK(queue.drain([&](const OutputLogQueue::Entry& entry)
        {
            received.emplace_back(entry._text.c_str());
        }) == OutputLogQueue::CAPACITY);
        REQUIRE(received.size() == OutputLogQueue::CAPACITY);
        for (size_t i = 0u; i < received.size(); ++i)
        {
            CHECK(received[i] == Util::StringFormat<string>("entry-{}", i + overflow));
        }

        queue.push({"discarded", Console::EntryType::INFO});
        queue.clear();
        queue.push({"retained", Console::EntryType::WARNING});
        received.clear();
        CHECK(queue.drain([&](const OutputLogQueue::Entry& entry)
        {
            CHECK(entry._type == Console::EntryType::WARNING);
            received.emplace_back(entry._text.c_str());
        }) == 1u);
        REQUIRE(received.size() == 1u);
        CHECK(received.front() == "retained");
    }

    TEST_CASE( "Editor output keeps serialized pushes from different threads in global order", "[editor][console][threading][render_smoke]" )
    {
        OutputLogQueue queue;
        const size_t total = GENERATE( size_t{ 3u }, OutputLogQueue::CAPACITY + 11u );
        const auto pushRange = [&]( const size_t first, const size_t end )
        {
            for ( size_t i = first; i < end; ++i )
            {
                queue.push( { Util::StringFormat<string>( "entry-{}", i ), Console::EntryType::INFO } );
            }
        };
        pushRange( 0u, total / 3u );
        std::thread( [&] { pushRange( total / 3u, 2u * total / 3u ); } ).join();
        pushRange( 2u * total / 3u, total );

        const size_t retained = std::min( total, OutputLogQueue::CAPACITY );
        size_t next = total - retained;
        const size_t drained = queue.drain( [&]( const OutputLogQueue::Entry& entry )
        {
            REQUIRE( entry._text.c_str() == Util::StringFormat<string>( "entry-{}", next ) );
            ++next;
        } );
        CHECK( drained == retained );
    }

    TEST_CASE( "Application Output follows new lines without pulling a reader back to the bottom", "[editor][console]" )
    {
        if constexpr ( !Config::Build::ENABLE_EDITOR )
        {
            SKIP( "Requires an editor build" );
        }
        platformInitRunListener::PlatformInit();
        const platformInitRunListener::LocalizationScope localization{};
        const auto suffix = std::chrono::steady_clock::now().time_since_epoch().count();
        const auto directory = getTemporaryDirectory().fileSystemPath() / ("divide-output-" + std::to_string( suffix ));
        REQUIRE( createDirectory( ResourcePath{ directory / "Editor" } ) == FileError::NONE );
        const ResourcePath previousXML = Paths::g_xmlDataLocation;
        Paths::g_xmlDataLocation = ResourcePath{ directory.string() };
        SCOPE_EXIT
        {
            Paths::g_xmlDataLocation = previousXML;
            const FileError removeError = removeDirectory( ResourcePath{ directory } );
            DIVIDE_UNUSED( removeError );
        };
        Application app;
        Kernel kernel{ EngineCommandLine{}, app };
        PlatformContext& context = kernel.platformContext();
        SCOPE_EXIT
        {
            Attorney::KernelTestAccess::ReleaseUninitializedManagers( kernel );
            context.terminate();
        };
        ImGuiContext* previous = ImGui::GetCurrentContext();
        ImGuiContext* gui = ImGui::CreateContext();
        SCOPE_EXIT
        {
            ImGui::DestroyContext( gui );
            ImGui::SetCurrentContext( previous );
        };
        ImGui::SetCurrentContext( gui );
        ImGuiIO& io = ImGui::GetIO();
        io.IniFilename = nullptr;
        io.BackendFlags |= ImGuiBackendFlags_RendererHasTextures;
        io.DisplaySize = ImVec2( 1024.f, 768.f );
        OutputWindow output( context.editor(), { .name = "Output test" } );
        const auto draw = [&]
        {
            output.backgroundUpdate();
            ImGui::NewFrame();
            ImGui::SetNextWindowSize( ImVec2( 900.f, 280.f ) );
            ImGui::Begin( "Output test" );
            output.drawInternal();
            ImGui::End();
            ImGui::Render();
        };
        for ( U32 i = 0; i < 60u; ++i )
        {
            output.PrintText( { "line\n", Console::EntryType::INFO } );
        }
        draw();
        draw();
        ImGuiWindow* parent = ImGui::FindWindowByName( "Output test" );
        REQUIRE( parent->DC.ChildWindows.Size == 1 );
        ImGuiWindow* log = parent->DC.ChildWindows[0];
        REQUIRE( log->ScrollMax.y > 100.f );
        REQUIRE( log->Scroll.y == log->ScrollMax.y );
        {
            OutputWindow other( context.editor(), { .name = "Independent output" } );
            other.PrintText( { "unrelated\n", Console::EntryType::INFO } );
            other.backgroundUpdate();
        }
        const F32 originalHeight = log->ScrollMax.y;
        ImGui::SetScrollY( log, 50.f );
        draw();
        output.PrintText( { "new line\n", Console::EntryType::INFO } );
        draw();
        CHECK( log->ScrollMax.y == originalHeight );
        draw();
        CHECK( log->Scroll.y == 50.f );
        ImGui::SetScrollY( log, log->ScrollMax.y );
        draw();
        output.PrintText( { "following\n", Console::EntryType::INFO } );
        draw();
        draw();
        CHECK( log->Scroll.y == log->ScrollMax.y );

        output.PrintText( { "hidden\n", Console::EntryType::INFO } );
        output.PrintText( { "line one\nline two\n", Console::EntryType::WARNING } );
        for ( U32 i = 2u; i < 256u; ++i )
        {
            output.PrintText( { "line\n", Console::EntryType::INFO } );
        }
        draw();
        draw();
        const F32 unfilteredHeight = log->ScrollMax.y;
        ImGui::ActivateItemByID( parent->GetID( "##Filter" ) );
        draw();
        io.AddInputCharactersUTF8( "line" );
        draw();
        draw();
        const F32 rowHeight = unfilteredHeight - log->ScrollMax.y;
        REQUIRE( rowHeight > 0.f );
        ImGui::SetScrollY( log, 100.f );
        draw();
        output.PrintText( { "line replacing a hidden message\n", Console::EntryType::INFO } );
        draw();
        CHECK( log->Scroll.y == 100.f );
        output.PrintText( { "line replacing two visible rows\n", Console::EntryType::INFO } );
        draw();
        CHECK( log->Scroll.y == 100.f - 2.f * rowHeight );
        for ( U32 i = 0u; i < 12u; ++i )
        {
            output.PrintText( { "line\n", Console::EntryType::INFO } );
        }
        draw();
        CHECK( log->Scroll.y == 0.f );
    }

    TEST_CASE( "Editor output safely publishes complete entries from concurrent producers", "[editor][console][threading][render_smoke]" )
    {
        OutputLogQueue queue;
        constexpr U32 producerCount = 4u;
        constexpr U32 entriesPerProducer = 128u;
        constexpr U32 total = producerCount * entriesPerProducer;
        std::array<U32, total> seen{};
        std::atomic_uint finished{0u};
        std::array<std::thread, producerCount> producers;
        for (U32 producer = 0u; producer < producerCount; ++producer)
        {
            producers[producer] = std::thread([&, producer]
            {
                for (U32 i = 0u; i < entriesPerProducer; ++i)
                {
                    queue.push({Util::StringFormat<string>("id-{}", producer * entriesPerProducer + i), Console::EntryType::INFO});
                }
                finished.fetch_add(1u, std::memory_order_release);
            });
        }

        U32 invalid = 0u;
        const auto record = [&](const OutputLogQueue::Entry& entry)
        {
            const std::string_view text{entry._text.c_str(), entry._text.length()};
            if (!text.starts_with("id-"))
            {
                ++invalid;
                return;
            }
            U32 id = 0u;
            const auto result = std::from_chars(text.data() + 3u, text.data() + text.size(), id);
            if (result.ec != std::errc{} || result.ptr != text.data() + text.size() || id >= total ||
                entry._type != Console::EntryType::INFO)
            {
                ++invalid;
                return;
            }
            ++seen[id];
        };
        while (finished.load(std::memory_order_acquire) != producerCount)
        {
            queue.drain(record);
            std::this_thread::yield();
        }
        for (std::thread& producer : producers)
        {
            producer.join();
        }
        queue.drain(record);

        CHECK(invalid == 0u);
        for (const U32 count : seen)
        {
            CHECK(count == 1u);
        }
    }

    TEST_CASE( "Editor output stays bounded when concurrent producers overflow it", "[editor][console][threading][render_smoke]" )
    {
        OutputLogQueue queue;
        constexpr U32 producerCount = 4u;
        constexpr U32 entriesPerProducer = static_cast<U32>(OutputLogQueue::CAPACITY);
        constexpr U32 total = producerCount * entriesPerProducer;
        std::array<std::thread, producerCount> producers;
        for (U32 producer = 0u; producer < producerCount; ++producer)
        {
            producers[producer] = std::thread([&, producer]
            {
                for (U32 i = 0u; i < entriesPerProducer; ++i)
                {
                    queue.push({Util::StringFormat<string>("id-{}", producer * entriesPerProducer + i), Console::EntryType::INFO});
                }
            });
        }
        for (std::thread& producer : producers)
        {
            producer.join();
        }

        std::array<U32, total> seen{};
        std::array<U32, producerCount> lastIndex{};
        U32 invalid = 0u;
        U32 outOfOrder = 0u;
        const size_t drained = queue.drain([&](const OutputLogQueue::Entry& entry)
        {
            const std::string_view text{entry._text.c_str(), entry._text.length()};
            U32 id = 0u;
            if (!text.starts_with("id-") ||
                std::from_chars(text.data() + 3u, text.data() + text.size(), id).ec != std::errc{} || id >= total)
            {
                ++invalid;
                return;
            }
            const U32 producer = id / entriesPerProducer;
            if (seen[id]++ == 0u && lastIndex[producer] != 0u && id <= lastIndex[producer] - 1u)
            {
                ++outOfOrder;
            }
            lastIndex[producer] = id + 1u;
        });

        CHECK(invalid == 0u);
        CHECK(outOfOrder == 0u);
        CHECK(drained == OutputLogQueue::CAPACITY);
        for (const U32 count : seen)
        {
            CHECK(count <= 1u);
        }
        CHECK(queue.drain([](const OutputLogQueue::Entry&) {}) == 0u);
    }
    TEST_CASE( "Editor output truncates long lines into inline entry storage", "[editor][console]" )
    {
        OutputLogQueue queue;
        const string exact( OutputLogQueue::MAX_TEXT_LENGTH, 'a' );
        string longLine( 4u * OutputLogQueue::TEXT_CAPACITY, 'b' );
        longLine.back() = '\n';
        const string longNoNewline( 2u * OutputLogQueue::TEXT_CAPACITY, 'c' );
        queue.push( { exact, Console::EntryType::INFO } );
        queue.push( { longLine, Console::EntryType::ERR } );
        queue.push( { longNoNewline, Console::EntryType::WARNING } );

        vector<OutputLogQueue::Entry> received;
        CHECK( queue.drain( [&]( const OutputLogQueue::Entry& entry )
        {
            received.push_back( entry );
        } ) == 3u );
        REQUIRE( received.size() == 3u );

        const auto view = []( const OutputLogQueue::Entry& entry )
        {
            return std::string_view{ entry._text.c_str(), entry._text.length() };
        };
        CHECK( view( received[0] ) == std::string_view{ exact.c_str(), exact.length() } );
        CHECK( received[0]._type == Console::EntryType::INFO );

        const std::string_view truncated = view( received[1] );
        CHECK( truncated.size() == OutputLogQueue::MAX_TEXT_LENGTH );
        CHECK( truncated.ends_with( " [...]\n" ) );
        CHECK( truncated.find_first_not_of( 'b' ) == OutputLogQueue::MAX_TEXT_LENGTH - OutputLogQueue::TRUNCATION_MARKER.size() - 1u );
        CHECK( received[1]._type == Console::EntryType::ERR );

        const std::string_view noNewline = view( received[2] );
        CHECK( noNewline.size() == OutputLogQueue::MAX_TEXT_LENGTH );
        CHECK( noNewline.ends_with( OutputLogQueue::TRUNCATION_MARKER ) );
        CHECK( received[2]._type == Console::EntryType::WARNING );

        for ( const OutputLogQueue::Entry& entry : received )
        {
            CHECK( entry._text.capacity() == OutputLogQueue::MAX_TEXT_LENGTH );
        }
    }

#if DVD_ALLOCATION_TRACKING
    TEST_CASE( "Editor output queues and drains entries without heap allocations", "[editor][console][mid_frame_alloc]" )
    {
        Attorney::AllocationTrackerTest::ResetSession();
        SCOPE_EXIT
        {
            Attorney::AllocationTrackerTest::ResetSession();
        };

        OutputLogQueue queue;
        vector<Console::OutputEntry> lines( OutputLogQueue::CAPACITY );
        for ( size_t i = 0u; i < lines.size(); ++i )
        {
            lines[i]._text = Util::StringFormat<string>( "line-{}: {}\n", i, string( i % ( 2u * OutputLogQueue::TEXT_CAPACITY ), 'x' ) );
        }
        vector<OutputLogQueue::Entry> ring( OutputLogQueue::CAPACITY );
        size_t writeIndex = 0u;
        const auto store = [&]( const OutputLogQueue::Entry& entry )
        {
            ring[writeIndex++ % ring.size()] = entry;
        };

        REQUIRE( Attorney::AllocationTrackerTest::BeginMidFrameTracking() != 0u );
        size_t drained = 0u;
        for ( U32 frame = 0u; frame < 4u; ++frame )
        {
            for ( const Console::OutputEntry& line : lines )
            {
                queue.push( line );
            }
            drained += queue.drain( store );
        }
        Attorney::AllocationTrackerTest::SuspendMidFrameTracking();
        {
            Attorney::AllocationTrackerTest::ScopedPresentationResume present{};
        }
        const Memory::FrameAllocationSnapshot snap = Attorney::AllocationTrackerTest::EndMidFrameTracking( true, 1u );

        CHECK( drained == 4u * OutputLogQueue::CAPACITY );
        CHECK( snap._valid );
        CHECK( snap._disallowed._count == 0u );
        CHECK( snap._disallowed._bytes == 0u );
        CHECK( snap._originCounts[to_base( Memory::AllocationOrigin::GLOBAL_NEW )] == 0u );
    }
#endif

    TEST_CASE( "Floating-point fields accept scientific input whatever their display format", "[editor]" )
    {
        constexpr std::array floatingPointTypes
        {
            PushConstantType::FLOAT, PushConstantType::DOUBLE,
            PushConstantType::VEC2, PushConstantType::VEC3, PushConstantType::VEC4,
            PushConstantType::DVEC2, PushConstantType::DVEC3, PushConstantType::DVEC4,
            PushConstantType::MAT2, PushConstantType::MAT3, PushConstantType::MAT4,
            PushConstantType::DMAT2, PushConstantType::DMAT3, PushConstantType::DMAT4,
            PushConstantType::FCOLOUR3, PushConstantType::FCOLOUR4
        };

        for ( U8 i = 0u; i < to_U8( PushConstantType::COUNT ); ++i )
        {
            const PushConstantType type = static_cast<PushConstantType>(i);
            const bool isFloatingPoint = std::find( floatingPointTypes.begin(), floatingPointTypes.end(), type ) != floatingPointTypes.end();
            CAPTURE( to_U32( i ) );

            EditorComponentField field = {};
            field._basicType = type;
            field._format = "%.3f";
            const ImGuiInputTextFlags flags = Util::GetDefaultFlagsForField( field );
            CHECK( ((flags & ImGuiInputTextFlags_CharsScientific) != 0) == isFloatingPoint );
            CHECK( ((flags & ImGuiInputTextFlags_CharsDecimal) != 0) == !isFloatingPoint );

            field._hexadecimal = true;
            const ImGuiInputTextFlags hexFlags = Util::GetDefaultFlagsForField( field );
            CHECK( (hexFlags & ImGuiInputTextFlags_CharsHexadecimal) != 0 );
            CHECK( (hexFlags & (ImGuiInputTextFlags_CharsScientific | ImGuiInputTextFlags_CharsDecimal)) == 0 );
        }
    }

    TEST_CASE( "Field edits on tiny floats count as changes for the setter and undo history", "[editor]" )
    {
        CHECK_FALSE( Util::FieldValueUnchanged( 1e-7f, 5e-8f ) );
        CHECK_FALSE( Util::FieldValueUnchanged( 1e-7f, 0.f ) );
        CHECK( Util::FieldValueUnchanged( 1e-7f, 1e-7f ) );
        CHECK( Util::FieldValueUnchanged( 3, 3 ) );
        CHECK_FALSE( Util::FieldValueUnchanged( 3, 4 ) );
    }

    TEST_CASE( "UI scale clamps to its range and never compounds with monitor scale", "[editor]" )
    {
        CHECK( EditorUIScale::ClampPercent( 10 ) == EditorUIScale::MIN_PERCENT );
        CHECK( EditorUIScale::ClampPercent( 999 ) == EditorUIScale::MAX_PERCENT );
        CHECK( EditorUIScale::ClampPercent( 100 ) == 100 );
        CHECK( EditorUIScale::DEFAULT_PERCENT == 100 );
        CHECK( EditorUIScale::MIN_PERCENT == 75 );
        CHECK( EditorUIScale::MAX_PERCENT == 200 );

        CHECK( EditorUIScale::EffectiveScale( 1.f, 100 ) == Catch::Approx( 1.f ) );
        CHECK( EditorUIScale::EffectiveScale( 1.5f, 100 ) == Catch::Approx( 1.5f ) );
        CHECK( EditorUIScale::EffectiveScale( 1.5f, 150 ) == Catch::Approx( 2.25f ) );
        CHECK( EditorUIScale::EffectiveScale( 2.f, 75 ) == Catch::Approx( 1.5f ) );
        CHECK( EditorUIScale::EffectiveScale( 1.f, 500 ) == Catch::Approx( 2.f ) );
        // Same inputs, same result: the value is derived, not accumulated.
        CHECK( EditorUIScale::EffectiveScale( 1.25f, 120 ) == EditorUIScale::EffectiveScale( 1.25f, 120 ) );
        // Invalid monitor scales fall back to 1.
        CHECK( EditorUIScale::EffectiveScale( 0.f, 100 ) == Catch::Approx( 1.f ) );
        CHECK( EditorUIScale::EffectiveScale( -2.f, 100 ) == Catch::Approx( 1.f ) );
        CHECK( EditorUIScale::EffectiveScale( std::numeric_limits<F32>::quiet_NaN(), 100 ) == Catch::Approx( 1.f ) );
        CHECK( EditorUIScale::EffectiveScale( std::numeric_limits<F32>::infinity(), 100 ) == Catch::Approx( 1.f ) );

        // Presets are strictly ascending, span [MIN_PERCENT, MAX_PERCENT], include DEFAULT_PERCENT, and match their labels.
        bool sawDefault = false;
        for ( size_t i = 0u; i < EditorUIScale::PRESETS.size(); ++i )
        {
            if ( i > 0u )
            {
                CHECK( EditorUIScale::PRESETS[i] > EditorUIScale::PRESETS[i - 1u] );
            }
            if ( EditorUIScale::PRESETS[i] == EditorUIScale::DEFAULT_PERCENT )
            {
                sawDefault = true;
            }
            CHECK( std::string( EditorUIScale::PRESET_LABELS[i] ) == std::to_string( EditorUIScale::PRESETS[i] ) + "%" );
        }
        CHECK( sawDefault );
    }

    TEST_CASE( "Scene view camera resolves only a live player", "[editor]" )
    {
        CHECK( SceneViewCamera::ResolvePlayer( 0u, 0u ) == SceneViewCamera::NO_PLAYER );
        CHECK( SceneViewCamera::ResolvePlayer( 1u, 0u ) == 0 );
        CHECK( SceneViewCamera::ResolvePlayer( 2u, 1u ) == 1 );
        CHECK( SceneViewCamera::ResolvePlayer( 1u, 1u ) == SceneViewCamera::NO_PLAYER );
        CHECK( SceneViewCamera::ResolvePlayer( 1u, 200u ) == SceneViewCamera::NO_PLAYER );
    }

    TEST_CASE( "Scene View links poses without taking control of gameplay cameras", "[editor][camera]" )
    {
        Camera editor{ "link-editor", Camera::Mode::FREE_FLY };
        Camera player{ "link-player", Camera::Mode::FREE_FLY };
        Camera scripted{ "link-scripted", Camera::Mode::SCRIPTED };

        CHECK( SceneViewCamera::ViewCount( 2u, &editor ) == 1u );
        CHECK( SceneViewCamera::ViewCount( 2u, nullptr ) == 2u );
        CHECK( SceneViewCamera::ViewCount( 0u, &editor ) == 0u );

        const SceneViewCamera::CameraPair cameras{ &editor, &player };
        const SceneViewCamera::CameraPair overridden{ &editor, &player, true };
        const SceneViewCamera::CameraPair driven{ &editor, &scripted };

        editor.setEye( { 1.f, 2.f, 3.f } );
        editor.setVerticalFoV( 75.f );
        player.setVerticalFoV( 55.f );
        editor.updateLookAt();
        player.updateLookAt();

        const float3 originalEye = player.snapshot()._eye;
        CHECK( overridden.syncFrom( editor ) == SceneViewCamera::CopyResult::REFUSED );
        CHECK( player.snapshot()._eye == originalEye );
        CHECK( driven.copy( false, true ) == SceneViewCamera::CopyResult::REFUSED );
        CHECK( cameras.syncFrom( scripted ) == SceneViewCamera::CopyResult::REFUSED );

        REQUIRE( cameras.syncFrom( editor ) == SceneViewCamera::CopyResult::CHANGED );
        CHECK( player.snapshot()._eye == editor.snapshot()._eye );
        CHECK( player.snapshot()._fov == Catch::Approx( 55.f ) );

        player.setEye( { 4.f, 5.f, 6.f } );
        player.updateLookAt();
        REQUIRE( overridden.syncFrom( player ) == SceneViewCamera::CopyResult::CHANGED );
        CHECK( editor.snapshot()._eye == player.snapshot()._eye );
        CHECK( editor.snapshot()._fov == Catch::Approx( 75.f ) );
    }

    TEST_CASE( "A perspective camera copy reports unchanged when pose and lens already match", "[editor][camera]" )
    {
        Camera* editorCamera = Camera::CreateCamera( "editor-copy-unchanged-editor", Camera::Mode::FREE_FLY );
        Camera* playerCamera = Camera::CreateCamera( "editor-copy-unchanged-player", Camera::Mode::FREE_FLY );
        SCOPE_EXIT
        {
            Camera::DestroyCamera( editorCamera );
            Camera::DestroyCamera( playerCamera );
        };

        editorCamera->setEye( { 1.f, 2.f, 3.f } );
        playerCamera->setEye( { 1.f, 2.f, 3.f } );
        editorCamera->setOrientation( playerCamera->snapshot()._orientation );
        editorCamera->setVerticalFoV( playerCamera->snapshot()._fov );
        editorCamera->setZPlanes( playerCamera->snapshot()._zPlanes );
        editorCamera->updateLookAt();
        playerCamera->updateLookAt();

        const SceneViewCamera::CameraPair cameras{ editorCamera, playerCamera, false };
        CHECK( cameras.copy( true, true ) == SceneViewCamera::CopyResult::UNCHANGED );

        playerCamera->setVerticalFoV( playerCamera->snapshot()._fov + 5.f );
        CHECK( cameras.copy( true, true ) == SceneViewCamera::CopyResult::CHANGED );
        CHECK( editorCamera->snapshot()._fov == Catch::Approx( playerCamera->snapshot()._fov ) );
    }

    TEST_CASE( "Copying the editor camera to the player keeps the player's lens", "[editor][camera]" )
    {
        Camera editor{ "lens-editor", Camera::Mode::FREE_FLY };
        Camera player{ "lens-player", Camera::Mode::FREE_FLY };

        editor.setVerticalFoV( 75.f );
        editor.setZPlanes( { 0.5f, 500.f } );
        editor.setAspectRatio( 2.f );
        player.setVerticalFoV( 55.f );
        player.setZPlanes( { 0.2f, 900.f } );
        player.setAspectRatio( 1.5f );
        editor.updateLookAt();
        player.updateLookAt();

        const SceneViewCamera::CameraPair cameras{ &editor, &player };
        CHECK( cameras.copy( false, true ) == SceneViewCamera::CopyResult::UNCHANGED );

        editor.setEye( { 1.f, 2.f, 3.f } );
        editor.setRotation( 30.f, 10.f, 0.f );
        editor.updateLookAt();
        REQUIRE( cameras.copy( false, true ) == SceneViewCamera::CopyResult::CHANGED );

        CHECK( player.snapshot()._eye == editor.snapshot()._eye );
        CHECK( player.snapshot()._orientation._elements == editor.snapshot()._orientation._elements );
        CHECK( player.snapshot()._fov == Catch::Approx( 55.f ) );
        CHECK( player.snapshot()._zPlanes == float2( 0.2f, 900.f ) );
        CHECK( player.snapshot()._aspectRatio == Catch::Approx( 1.5f ) );
    }

    TEST_CASE( "Editor key routing keeps press and release together across focus changes", "[editor][input]" )
    {
        EditorKeyRouting routing;
        constexpr U8 key = 17u;
        CHECK_FALSE( routing.route(key, true, false) );
        CHECK_FALSE( routing.route(key, true, true) );
        CHECK_FALSE( routing.route(key, false, true) );
        CHECK( routing.route(key, true, true) );
        CHECK( routing.consumedPress(key) );
        CHECK( routing.route(key, false, false) );
        CHECK_FALSE( routing.consumedPress(key) );
        CHECK_FALSE( routing.route(key, true, false) );
        CHECK_FALSE( routing.route(key, false, false) );

        // An unconsumed press forwarded to ImGui still tracks the forwarded state until released.
        routing.markForwarded(key);
        CHECK_FALSE( routing.route(key, true, false) );
        CHECK_FALSE( routing.consumedPress(key) );
        CHECK( routing.forwardedPress(key) );
        CHECK_FALSE( routing.route(key, false, false) );
        CHECK_FALSE( routing.forwardedPress(key) );
    }

    TEST_CASE( "Held keys keep their owner while the editor is closed and after it reopens", "[editor][input]" )
    {
        EditorKeyRouting routing;
        constexpr U8 owned = 17u;
        constexpr U8 forwarded = 18u;
        constexpr U8 game = 19u;
        CHECK( routing.route(owned, true, true) );
        CHECK_FALSE( routing.route(forwarded, true, false) );
        routing.markForwarded(forwarded);
        routing.suspend();
        CHECK( routing.consumedPress(owned) );
        CHECK_FALSE( routing.forwardedPress(forwarded) );
        CHECK_FALSE( routing.routeWhileClosed(forwarded, false) );

        // Pressed while closed and released after a reopen that captures the keyboard: still the game's
        CHECK_FALSE( routing.routeWhileClosed(game, true) );
        CHECK_FALSE( routing.route(game, true, true) );
        CHECK_FALSE( routing.route(game, false, true) );

        // A game key held across the close and reopen with no events in between
        CHECK_FALSE( routing.route(game, true, false) );
        routing.suspend();
        CHECK_FALSE( routing.route(game, true, true) );
        CHECK_FALSE( routing.route(game, false, true) );

        // Held through the reopen: its repeats and, once reopened, its release stay the editor's
        CHECK( routing.routeWhileClosed(owned, true) );
        CHECK( routing.route(owned, false, false) );

        // Released and pressed again while closed: the release is swallowed once and the new press is the game's
        CHECK( routing.route(owned, true, true) );
        routing.suspend();
        CHECK( routing.routeWhileClosed(owned, false) );
        CHECK_FALSE( routing.routeWhileClosed(owned, true) );
        CHECK_FALSE( routing.consumedPress(owned) );
        // Reopened with the keyboard captured: the repeat and the release still reach the game
        CHECK_FALSE( routing.route(owned, true, true) );
        CHECK_FALSE( routing.route(owned, false, true) );
    }
}
