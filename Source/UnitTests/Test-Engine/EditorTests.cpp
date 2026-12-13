// Copyright (c) 2026 DIVIDE-Studio

#include "UnitTests/unitTestCommon.h"
#include "UnitTests/Test-Engine/AllocationTrackerTestAccess.h"
#include "Editor/Headers/Editor.h"
#include "Rendering/Camera/Headers/Camera.h"
#include "Rendering/Camera/Headers/CameraTrack.h"
#include "Editor/Headers/GizmoSelectionRefresh.h"
#include "Editor/Headers/OutputLogQueue.h"
#include "Editor/Headers/Utils.h"
#include "Editor/Widgets/Headers/MenuBar.h"
#include "ECS/Components/Headers/EditorComponent.h"

#include <charconv>

namespace Divide
{
    TEST_CASE( "Scene View replaces split screen with one editor view only while editing", "[editor][camera][render_smoke]" )
    {
        Camera editor( "Editor", Camera::Mode::FREE_FLY );
        CHECK( SceneViewCamera::ViewCount( 2u, &editor ) == 1u );
        CHECK( SceneViewCamera::ViewCount( 2u, nullptr ) == 2u );
        CHECK( SceneViewCamera::ViewCount( 0u, &editor ) == 0u );
    }

    TEST_CASE( "Scene View can follow but never drive a gameplay override", "[editor][camera][render_smoke]" )
    {
        Camera editor( "Editor", Camera::Mode::FREE_FLY );
        Camera gameplay( "Scene camera", Camera::Mode::FREE_FLY );
        gameplay.setEye( 3.f, 4.f, 5.f );
        const SceneViewCamera::CameraPair cameras{ &editor, &gameplay, true };
        cameras.syncFrom( editor );
        cameras.copy( false, true );
        CHECK( gameplay.snapshot()._eye == float3( 3.f, 4.f, 5.f ) );
        cameras.syncFrom( gameplay );
        CHECK( editor.snapshot()._eye == gameplay.snapshot()._eye );
        CHECK( SceneViewCamera::CameraPair{}.access( true ) == SceneViewCamera::PoseAccess::NO_CAMERA );
    }

    TEST_CASE( "Scene View retries the starting camera copy after editor playback releases it", "[editor][camera][render_smoke]" )
    {
        Camera editor( "Editor", Camera::Mode::SCRIPTED );
        Camera player( "New scene", Camera::Mode::FREE_FLY );
        editor.setEye( 1.f, 2.f, 3.f );
        player.setEye( 4.f, 5.f, 6.f );
        player.setOrientation( CameraOrientation( 45.f, 10.f, 0.f ) );
        SceneViewCamera::CameraPair cameras{ &editor };
        CHECK( cameras.copy( true, true ) == SceneViewCamera::CopyResult::REFUSED );
        cameras._gameplay = &player;
        CHECK( cameras.copy( true, true ) == SceneViewCamera::CopyResult::REFUSED );
        CHECK( editor.snapshot()._eye == float3( 1.f, 2.f, 3.f ) );

        editor.mode( Camera::Mode::FREE_FLY );
        REQUIRE( cameras.copy( true, true ) == SceneViewCamera::CopyResult::CHANGED );
        CHECK( editor.snapshot()._eye == player.snapshot()._eye );
        CHECK( editor.snapshot()._orientation._elements == player.snapshot()._orientation._elements );
    }

    TEST_CASE( "Camera Link copies pose only and keeps the destination's control state", "[editor][camera][render_smoke]" )
    {
        Camera source( "Source", Camera::Mode::FREE_FLY );
        Camera destination( "Destination", Camera::Mode::FIRST_PERSON );

        source.setProjection( 1.f, 60.f, float2{ 0.1f, 500.f } );
        destination.setProjection( 1.6f, 45.f, float2{ 0.3f, 200.f } );
        destination.speedFactor( float3{ 2.f, 3.f, 4.f } );
        destination.rotationLocked( true );
        destination.movementLocked( true );

        source.setEye( float3{ 1.f, 2.f, 3.f } );
        source.setOrientation( CameraOrientation( 37.f, 12.f, 5.f ) );
        source.updateLookAt();

        const SceneViewCamera::CameraPair cameras{ &source, &destination };
        cameras.syncFrom( source );
        CHECK( destination.snapshot()._eye == source.snapshot()._eye );
        CHECK( destination.snapshot()._orientation._elements == source.snapshot()._orientation._elements );
        CHECK( destination.mode() == Camera::Mode::FIRST_PERSON );
        CHECK( destination.speedFactor() == float3( 2.f, 3.f, 4.f ) );
        CHECK( destination.rotationLocked() );
        CHECK( destination.movementLocked() );
        CHECK( F32{ destination.snapshot()._fov } == Catch::Approx( 45.f ) );
        CHECK( destination.snapshot()._zPlanes.min == Catch::Approx( 0.3f ) );
        CHECK( destination.snapshot()._zPlanes.max == Catch::Approx( 200.f ) );
        CHECK( destination.snapshot()._aspectRatio == Catch::Approx( 1.6f ) );

        destination.setEye( 7.f, 8.f, 9.f );
        cameras.syncFrom( destination );
        CHECK( source.snapshot()._eye == float3( 7.f, 8.f, 9.f ) );
    }

    TEST_CASE( "Camera Link reports a change only when the destination pose moves", "[editor][camera][render_smoke]" )
    {
        Camera editor( "Editor", Camera::Mode::FREE_FLY );
        Camera gameplay( "Gameplay", Camera::Mode::FREE_FLY );
        Camera unrelated( "Unrelated", Camera::Mode::FREE_FLY );
        editor.setEye( 1.f, 2.f, 3.f );
        editor.updateLookAt();

        const SceneViewCamera::CameraPair cameras{ &editor, &gameplay };
        CHECK( cameras.syncFrom( editor ) == SceneViewCamera::CopyResult::CHANGED );
        CHECK( cameras.syncFrom( editor ) == SceneViewCamera::CopyResult::UNCHANGED );
        CHECK( cameras.syncFrom( gameplay ) == SceneViewCamera::CopyResult::UNCHANGED );
        CHECK( cameras.syncFrom( unrelated ) == SceneViewCamera::CopyResult::REFUSED );
        CHECK( SceneViewCamera::CameraPair{ &editor, &gameplay, true }.syncFrom( editor ) == SceneViewCamera::CopyResult::REFUSED );
    }

    TEST_CASE( "Camera Link refuses to write scripted or target-driven cameras", "[editor][camera][render_smoke]" )
    {
        Camera source( "Source", Camera::Mode::FREE_FLY );
        source.setEye( float3{ 5.f, 6.f, 7.f } );
        source.setOrientation( CameraOrientation( 90.f, 0.f, 0.f ) );
        source.updateLookAt();

        for ( const Camera::Mode mode : { Camera::Mode::SCRIPTED, Camera::Mode::ORBIT, Camera::Mode::THIRD_PERSON } )
        {
            CAPTURE( to_base( mode ) );
            Camera destination( "Destination", mode );
            destination.setEye( float3{ -1.f, -2.f, -3.f } );
            destination.updateLookAt();

            const SceneViewCamera::CameraPair cameras{ &source, &destination };
            cameras.syncFrom( source );
            cameras.copy( false, true );
            CHECK( destination.snapshot()._eye == float3( -1.f, -2.f, -3.f ) );
            CHECK( destination.mode() == mode );
        }
    }

    TEST_CASE( "Manual camera copy includes the lens but keeps the destination aspect and mode", "[editor][camera][render_smoke]" )
    {
        Camera source( "Source", Camera::Mode::FREE_FLY );
        Camera destination( "Destination", Camera::Mode::FIRST_PERSON );

        source.setProjection( 1.f, 75.f, float2{ 0.5f, 800.f } );
        source.setEye( float3{ 4.f, 5.f, 6.f } );
        source.setOrientation( CameraOrientation( 10.f, 20.f, 0.f ) );
        source.updateLookAt();
        destination.setProjection( 1.6f, 45.f, float2{ 0.3f, 200.f } );

        SceneViewCamera::CameraPair{ &destination, &source }.copy( true, true );
        CHECK( destination.snapshot()._eye == source.snapshot()._eye );
        CHECK( destination.snapshot()._orientation._elements == source.snapshot()._orientation._elements );
        CHECK( F32{ destination.snapshot()._fov } == Catch::Approx( 75.f ) );
        CHECK( destination.snapshot()._zPlanes.min == Catch::Approx( 0.5f ) );
        CHECK( destination.snapshot()._zPlanes.max == Catch::Approx( 800.f ) );
        CHECK( destination.snapshot()._aspectRatio == Catch::Approx( 1.6f ) );
        CHECK( destination.mode() == Camera::Mode::FIRST_PERSON );
    }

    TEST_CASE( "Manual camera copy leaves the lens alone for orthographic cameras", "[editor][camera][render_smoke]" )
    {
        Camera source( "Source", Camera::Mode::FREE_FLY );
        Camera destination( "Destination", Camera::Mode::FREE_FLY );

        source.setProjection( 1.f, 75.f, float2{ 0.5f, 800.f } );
        destination.setProjection( float4{ -1.f, 1.f, -1.f, 1.f }, float2{ 0.2f, 50.f } );
        REQUIRE( destination.snapshot()._isOrthoCamera );

        source.setEye( float3{ 4.f, 5.f, 6.f } );
        source.updateLookAt();
        SceneViewCamera::CameraPair{ &destination, &source }.copy( true, true );

        CHECK( destination.snapshot()._eye.x == 4.f );
        CHECK( destination.snapshot()._isOrthoCamera );
        CHECK( destination.snapshot()._zPlanes.min == Catch::Approx( 0.2f ) );
        CHECK( destination.snapshot()._zPlanes.max == Catch::Approx( 50.f ) );
    }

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
        U32 invalid = 0u;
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
            ++seen[id];
        });

        CHECK(invalid == 0u);
        CHECK(drained >= OutputLogQueue::CAPACITY);
        CHECK(drained < 2u * OutputLogQueue::CAPACITY);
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
    TEST_CASE( "Editor output queues and drains warm entries without heap allocations", "[editor][console][mid_frame_alloc]" )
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

        // Warm-up: the queue keeps its blocks and this thread's producer after the first burst.
        for ( const Console::OutputEntry& line : lines )
        {
            queue.push( line );
        }
        CHECK( queue.drain( store ) == OutputLogQueue::CAPACITY );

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
}
