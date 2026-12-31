// Copyright (c) 2026 DIVIDE-Studio

#include "UnitTests/unitTestCommon.h"
#include "Rendering/RenderPass/Headers/PassFeatures.h"
#include "UnitTests/Test-Engine/AllocationTrackerTestAccess.h"
#include "UnitTests/Test-Engine/KernelTestAccess.h"
#include "Core/Headers/Application.h"
#include "Core/Headers/Kernel.h"
#include "Core/Headers/PlatformContext.h"
#include "Platform/File/Headers/FileManagement.h"
#include "Editor/Headers/Editor.h"
#include "Editor/Headers/FieldEditStarts.h"
#include "Editor/Headers/GizmoSelectionRefresh.h"
#include "Editor/Headers/NodeRequestQueue.h"
#include "Editor/Headers/OutputLogQueue.h"
#include "Editor/Headers/Utils.h"
#include "Editor/Widgets/Headers/DockedWindow.h"
#include "Editor/Widgets/Headers/MenuBar.h"
#include "Editor/Widgets/DockedWindows/Headers/NodePreviewWindow.h"
#include "Editor/Widgets/DockedWindows/Headers/OutputWindow.h"
#include "Rendering/Camera/Headers/Camera.h"
#include "ECS/Components/Headers/EditorComponent.h"
#include "Utility/Headers/XMLNode.h"
#include "Utility/Headers/XMLParser.h"

#include <charconv>
#include <imgui_internal.h>

namespace Divide
{
    TEST_CASE( "Node Preview excludes scene lighting inputs without changing other stages",
               "[editor][render]" )
    {
        const PassFeatures preview = FeaturesForStage( RenderStage::NODE_PREVIEW );
        CHECK_FALSE( preview._sceneLighting );
        for ( const std::string_view define : { "NODE_PREVIEW_STUDIO", "NO_FOG", "NO_DECALS", "NO_SSAO",
                                               "NO_SSR", "DISABLE_WORLD_AO", "DISABLE_SHADOW_MAPPING" } )
        {
            CAPTURE( define );
            CHECK( std::ranges::find( preview._materialDefines,
                                      define ) != preview._materialDefines.end() );
        }
        for ( const RenderStage stage : { RenderStage::DISPLAY, RenderStage::REFLECTION, RenderStage::REFRACTION, RenderStage::SHADOW } )
        {
            CAPTURE( stage );
            CHECK( FeaturesForStage( stage )._sceneLighting );
            CHECK( FeaturesForStage( stage )._materialDefines.empty() );
        }
    }

    TEST_CASE( "Launcher theme updates preserve saved editor preferences", "[editor][xml]" )
    {
        const ResourcePath directory = getTemporaryDirectory() /
            ( "divide-theme-" + std::to_string( std::chrono::steady_clock::now().time_since_epoch().count() ) );
        REQUIRE( createDirectory( directory ) == FileError::NONE );
        SCOPE_EXIT
        {
            CHECK( removeDirectory( directory ) == FileError::NONE );
        };

        std::string error;
        constexpr std::string_view SETTINGS =
            "<editor><theme>Light</theme><uiScalePercent>150</uiScalePercent><grid enabled_scene='true'/></editor>";
        SECTION( "Updating an existing setting" )
        {
            REQUIRE( writeFile( directory, "Editor.xml", SETTINGS.data(), SETTINGS.size(), FileType::TEXT ) == FileError::NONE );
        }
        SECTION( "Restoring the backup when the primary file is missing" )
        {
            REQUIRE( writeFile( directory, "Editor.xml.bak", SETTINGS.data(), SETTINGS.size(), FileType::TEXT ) == FileError::NONE );
        }
        SECTION( "Restoring the backup when the primary file is unreadable" )
        {
            constexpr std::string_view TRUNCATED = "<editor><theme>Li";
            REQUIRE( writeFile( directory, "Editor.xml", TRUNCATED.data(), TRUNCATED.size(), FileType::TEXT ) == FileError::NONE );
            REQUIRE( writeFile( directory, "Editor.xml.bak", SETTINGS.data(), SETTINGS.size(), FileType::TEXT ) == FileError::NONE );
        }
        SECTION( "First run" )
        {
            REQUIRE( EditorTheme::SavePreference( directory, EditorTheme::SYSTEM, error ) );
            XML::Document saved;
            REQUIRE( saved.load( directory / "Editor.xml", XML::Whitespace::KEEP ) );
            CHECK( saved.root().child( "editor" ).child( "theme" ).text() == "System" );
            return;
        }
        SECTION( "An unreadable document must not be replaced" )
        {
            constexpr std::string_view INVALID = "<editor>";
            REQUIRE( writeFile( directory, "Editor.xml", INVALID.data(), INVALID.size(), FileType::TEXT ) == FileError::NONE );
            CHECK_FALSE( EditorTheme::SavePreference( directory, EditorTheme::SYSTEM, error ) );
            CHECK_FALSE( error.empty() );
            std::string original;
            REQUIRE( readFile( directory / "Editor.xml", FileType::TEXT, original ) == FileError::NONE );
            CHECK( original == INVALID );
            return;
        }

        REQUIRE( EditorTheme::SavePreference( directory, EditorTheme::DIVIDE_DARK, error ) );
        XML::Document saved;
        REQUIRE( saved.load( directory / "Editor.xml", XML::Whitespace::KEEP ) );
        const XML::Node editor = saved.root().child( "editor" );
        CHECK( editor.child( "theme" ).text() == "Dark" );
        CHECK( editor.child( "uiScalePercent" ).value( 0 ) == 150 );
        CHECK( editor.child( "grid" ).attribute( "enabled_scene", false ) );
    }

    TEST_CASE( "The editor keeps a launcher theme until its own theme is changed", "[editor]" )
    {
        using namespace EditorTheme;
        CHECK( ThemeToSave( DIVIDE_LIGHT, false, DIVIDE_DARK ) == DIVIDE_DARK );
        CHECK( ThemeToSave( DIVIDE_LIGHT, true, DIVIDE_DARK ) == DIVIDE_LIGHT );
        CHECK( ThemeToSave( SYSTEM, false, std::nullopt ) == SYSTEM );
    }

    TEST_CASE( "Repeated editor saves keep a launcher theme equal to the shared default", "[editor][xml]" )
    {
        const ResourcePath directory = getTemporaryDirectory() /
            ( "divide-theme-saves-" + std::to_string( std::chrono::steady_clock::now().time_since_epoch().count() ) );
        REQUIRE( createDirectory( directory ) == FileError::NONE );
        SCOPE_EXIT
        {
            CHECK( removeDirectory( directory ) == FileError::NONE );
        };
        constexpr std::string_view SHARED = "<editor><theme>System</theme></editor>";
        REQUIRE( writeFile( directory, "Shared.xml", SHARED.data(), SHARED.size(), FileType::TEXT ) == FileError::NONE );
        XML::Document shared{ XML::KeyCase::INSENSITIVE };
        REQUIRE( shared.load( directory / "Shared.xml", XML::Whitespace::TRIM ) );
        const XML::Node defaults = shared.root().child( "editor" );
        const ResourcePath file = directory / EditorTheme::SETTINGS_FILE_NAME;

        CHECK_FALSE( EditorTheme::SavedPreference( file, defaults ).has_value() );

        std::string error;
        REQUIRE( EditorTheme::SavePreference( directory, EditorTheme::DIVIDE_LIGHT, error ) );
        CHECK( EditorTheme::SavedPreference( file, defaults ) == EditorTheme::DIVIDE_LIGHT );
        REQUIRE( EditorTheme::SavePreference( directory, EditorTheme::SYSTEM, error ) );

        for ( I32 save = 0; save < 2; ++save )
        {
            CAPTURE( save );
            const I32 theme = EditorTheme::ThemeToSave( EditorTheme::DIVIDE_LIGHT, false, EditorTheme::SavedPreference( file, defaults ) );
            CHECK( theme == EditorTheme::SYSTEM );

            XML::detail::SerializerContext settings;
            settings._rootNodeName = "editor";
            settings._defaults     = defaults;
            const XML::Node editor = settings._document.root().ensureChild( "editor" );
            REQUIRE( editor.valid() );
            settings.put( "theme", std::string_view{ EditorTheme::NAMES[theme] } );
            REQUIRE( settings.write( directory, EditorTheme::SETTINGS_FILE_NAME ) );
        }

        constexpr std::string_view UNRELATED = "<other/>";
        REQUIRE( writeFile( directory, EditorTheme::SETTINGS_FILE_NAME, UNRELATED.data(), UNRELATED.size(), FileType::TEXT ) == FileError::NONE );
        CHECK_FALSE( EditorTheme::SavedPreference( file, defaults ).has_value() );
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

    TEST_CASE( "Default integer field formats print and parse the full 64-bit range", "[editor]" )
    {
        const auto checkRoundTrip = []( const ImGuiDataType dataType, const auto value, const bool hex, const char* expected )
        {
            const char* format = Util::GetFormat( dataType, "", hex );
            const string text = Util::FormatFieldValue( dataType, &value, format );
            CHECK( text == expected );

            std::remove_const_t<decltype( value )> parsed{};
            ImGui::DataTypeApplyFromText( text.c_str(), dataType, &parsed, format );
            CHECK( parsed == value );
        };

        checkRoundTrip( ImGuiDataType_U64, U64_MAX, false, "18446744073709551615" );
        checkRoundTrip( ImGuiDataType_U64, U64{ 1u } << 32u, false, "4294967296" );
        checkRoundTrip( ImGuiDataType_U64, U64{ 1u } << 32u, true, "0000000100000000" );
        checkRoundTrip( ImGuiDataType_S64, std::numeric_limits<I64>::lowest(), false, "-9223372036854775808" );
        checkRoundTrip( ImGuiDataType_S64, I64{ 1 } << 32, true, "0000000100000000" );
        checkRoundTrip( ImGuiDataType_S64, I64{ -1 }, true, "FFFFFFFFFFFFFFFF" );
        checkRoundTrip( ImGuiDataType_S32, I32{ -1 }, true, "FFFFFFFF" );
        checkRoundTrip( ImGuiDataType_U32, U32_MAX, false, "4294967295" );
        checkRoundTrip( ImGuiDataType_S32, std::numeric_limits<I32>::lowest(), false, "-2147483648" );

        CHECK( std::string_view{ Util::GetFormat( ImGuiDataType_U64, "%.2e", false ) } == "%.2e" );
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
        CHECK( driven.copy( false ) == SceneViewCamera::CopyResult::REFUSED );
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

    TEST_CASE( "A Scene View camera copy keeps the lens of the camera it moves", "[editor][camera]" )
    {
        const bool toEditor = GENERATE( false, true );
        CAPTURE( toEditor );
        Camera editor{ "lens-editor", Camera::Mode::FREE_FLY };
        Camera player{ "lens-player", Camera::Mode::FREE_FLY };
        Camera& source      = toEditor ? player : editor;
        Camera& destination = toEditor ? editor : player;

        source.setProjection( 2.f, 75.f, float2{ 0.5f, 500.f } );
        destination.setProjection( 1.5f, 55.f, float2{ 0.2f, 900.f } );
        source.updateLookAt();
        destination.updateLookAt();

        const SceneViewCamera::CameraPair cameras{ &editor, &player };
        CHECK( cameras.copy( toEditor ) == SceneViewCamera::CopyResult::UNCHANGED );

        source.setEye( { 1.f, 2.f, 3.f } );
        source.setRotation( 30.f, 10.f, 0.f );
        source.updateLookAt();
        REQUIRE( cameras.copy( toEditor ) == SceneViewCamera::CopyResult::CHANGED );

        CHECK( destination.snapshot()._eye == source.snapshot()._eye );
        CHECK( destination.snapshot()._orientation._elements == source.snapshot()._orientation._elements );
        CHECK( destination.snapshot()._fov == Catch::Approx( 55.f ) );
        CHECK( destination.snapshot()._zPlanes == float2( 0.2f, 900.f ) );
        CHECK( destination.snapshot()._aspectRatio == Catch::Approx( 1.5f ) );
    }

    TEST_CASE( "Node Preview isolates every button from scene bindings, including during a drag lock", "[editor][input][selection]" )
    {
        const bool locked = GENERATE( false, true );
        for ( U8 i = 0u; i < to_base( Input::MouseButton::COUNT ); ++i )
        {
            const Input::MouseButton button = static_cast<Input::MouseButton>( i );
            CAPTURE( i, locked );
            PreviewMouseRouting routing;

            CHECK( routing.route( button, true, true, locked ) );
            CHECK( routing.owns( button ) == !locked );
            CHECK( routing.route( button, false, false, !locked ) );
            CHECK_FALSE( routing.anyOwned() );

            CHECK_FALSE( routing.route( button, true, false, locked ) );
            CHECK_FALSE( routing.route( button, false, true, locked ) );
        }
    }

    TEST_CASE( "Node Preview drag-out and focus loss cannot turn a button release into a scene click", "[editor][input][selection]" )
    {
        using enum Input::MouseButton;
        PreviewMouseRouting routing;
        REQUIRE( routing.route( MB_Right, true, true ) );
        CHECK( routing.route( MB_Left, true, false ) );
        CHECK_FALSE( routing.owns( MB_Left ) );
        CHECK( routing.route( MB_Left, false, false ) );
        CHECK( routing.owns( MB_Right ) );
        routing.cancel();
        CHECK_FALSE( routing.anyOwned() );
        CHECK( routing.route( MB_Right, false, false ) );

        REQUIRE( routing.route( MB_Left, true, true ) );
        routing.cancel();
        CHECK_FALSE( routing.route( MB_Left, true, false ) );
        CHECK_FALSE( routing.route( MB_Left, false, false ) );
    }

    TEST_CASE( "A model that is still loading is never added after a scene change", "[editor][resource]" )
    {
        using Queue = NodeRequestQueue<string>;
        using AssetState = Queue::AssetState;
        const NodeAssets pendingModel{ ._models = { { ._generation = 1u, ._index = 7u } } };

        Queue queue;
        AssetState state = AssetState::LOADING;
        U32 loads = 0u, releases = 0u;
        vector<AssetState> applied;
        const auto process = [&queue, &state, &loads, &releases, &applied, &pendingModel]( const bool canApply = true )
        {
            queue.process( canApply,
                           [&loads, &pendingModel]( const string& ) { ++loads; return pendingModel; },
                           [&state, &pendingModel]( const NodeAssets& assets ) { CHECK( assets == pendingModel ); return state; },
                           [&releases, &applied]( const Queue::Request& request ) { CHECK( releases == 0u ); applied.push_back( request._assetState ); },
                           [&releases, &pendingModel]( NodeAssets& assets ) { CHECK( assets == pendingModel ); ++releases; } );
        };

        queue.push( { ._node = "large.gltf", ._assetState = AssetState::NOT_REQUESTED } );

        SECTION( "The scene changes before the load starts" )
        {
            queue.cancel();
            process();
            CHECK( loads == 0u );
            CHECK( releases == 0u );
            CHECK( applied.empty() );
            CHECK( queue.empty() );
        }

        SECTION( "The scene changes during the load" )
        {
            process();
            queue.cancel();
            process();
            CHECK( releases == 0u );
            CHECK_FALSE( queue.empty() );

            state = GENERATE( AssetState::READY, AssetState::FAILED );
            // Also while the simulation plays or no scene is open
            process( false );
            CHECK( loads == 1u );
            CHECK( releases == 1u );
            CHECK( applied.empty() );
            CHECK( queue.empty() );
        }

        SECTION( "The same scene stays open" )
        {
            process();
            process();
            CHECK( loads == 1u );
            CHECK( applied.empty() );

            state = GENERATE( AssetState::READY, AssetState::FAILED );
            process( false );
            CHECK( applied.empty() );
            CHECK( releases == 0u );

            process();
            CHECK( applied == vector<AssetState>{ state } );
            CHECK( releases == 1u );
            CHECK( queue.empty() );
        }
    }

    TEST_CASE( "Undo and Redo of added nodes run in order", "[editor][undo]" )
    {
        using Queue = NodeRequestQueue<string>;
        using AssetState = Queue::AssetState;
        const NodeAssets model{ ._models = { { ._generation = 1u, ._index = 7u } } };

        Queue queue;
        AssetState modelState = AssetState::LOADING;
        vector<string> applied, requested;
        const auto process = [&queue, &modelState, &applied, &requested, &model]( const bool canApply = true )
        {
            applied.clear();
            requested.clear();
            queue.process( canApply,
                           [&requested, &model]( const string& node ) { requested.push_back( node ); return model; },
                           [&modelState]( const NodeAssets& ) { return modelState; },
                           [&applied]( const Queue::Request& request ) { applied.push_back( request._node ); },
                           []( NodeAssets& ) {} );
        };

        // A removed node only leaves the scene when the frame ends
        queue.push( { ._node = "undo child", ._add = false, ._inOrder = true } );
        queue.push( { ._node = "undo parent", ._add = false, ._inOrder = true } );
        queue.push( { ._node = "new box" } );
        process();
        CHECK( applied == vector<string>{ "undo child" } );
        CHECK( queue.waitsInOrder() );
        process();
        CHECK( applied == vector<string>{ "undo parent" } );
        CHECK_FALSE( queue.waitsInOrder() );
        CHECK_FALSE( queue.empty() );
        process();
        CHECK( applied == vector<string>{ "new box" } );

        // A child can't come back before its parent has loaded
        queue.push( { ._node = "redo parent", ._assetState = AssetState::NOT_REQUESTED, ._inOrder = true } );
        queue.push( { ._node = "redo child", ._inOrder = true } );
        queue.push( { ._node = "new sky" } );
        process();
        CHECK( applied.empty() );
        CHECK( queue.waitsInOrder() );
        modelState = AssetState::READY;
        process();
        CHECK( applied == vector<string>{ "redo parent", "redo child", "new sky" } );
        CHECK( queue.empty() );
        CHECK_FALSE( queue.waitsInOrder() );

        // Until Undo has taken a node out, nobody knows what Redo has to load
        queue.push( { ._node = "undo model", ._add = false, ._inOrder = true } );
        queue.push( { ._node = "redo model", ._assetState = AssetState::NOT_REQUESTED, ._inOrder = true } );
        process( false );
        process();
        CHECK( applied == vector<string>{ "undo model" } );
        CHECK( requested.empty() );
        process();
        CHECK( requested == vector<string>{ "redo model" } );
        CHECK( applied == vector<string>{ "redo model" } );

        queue.push( { ._node = "undo box", ._add = false, ._inOrder = true } );
        queue.cancel();
        CHECK_FALSE( queue.waitsInOrder() );
    }

    TEST_CASE( "Node Preview orbit and wheel zoom drive the preview camera on their own", "[editor][input][camera]" )
    {
        Camera camera{ "preview-input-camera-test", Camera::Mode::ORBIT };
        camera.setProjection( 1.f, 60.f, float2{ 0.1f, 1000.f } );
        camera.lookAt( float3{ 2.f, 3.f, 8.f }, VECTOR3_ZERO, WORLD_Y_AXIS );
        const float3 centre{ -7.f, 4.f, 2.f };
        NodePreviewWindow::UpdateCamera( camera, centre, 2.f, true );
        const F32    radius  = camera.curRadius();
        const float3 forward = camera.viewMatrix().getForwardDirection();

        const auto checkOrbit = [&camera, &centre, radius]( const F32 xRel, const F32 yRel )
        {
            CAPTURE( xRel, yRel );
            NodePreviewWindow::OrbitCamera( camera, xRel, yRel );
            // The rotation must be applied before the eye is placed, or the subject drifts off-centre
            NodePreviewWindow::UpdateCamera( camera, centre, 2.f, false );
            const float4 target = camera.viewMatrix() * float4{ centre.x, centre.y, centre.z, 1.f };
            CHECK( std::abs( target.x ) < 0.001f );
            CHECK( std::abs( target.y ) < 0.001f );
            CHECK( target.z == Catch::Approx( -radius ).margin( 0.001f ) );
            CHECK( camera.curRadius() == radius );
        };

        checkOrbit( 24.f, 0.f );
        const float3 afterYaw = camera.viewMatrix().getForwardDirection();
        CHECK( afterYaw != forward );
        checkOrbit( 0.f, 12.f );
        CHECK( camera.viewMatrix().getForwardDirection() != afterYaw );
        const F32 before = camera.curRadius();
        NodePreviewWindow::ZoomCamera( camera, 1 );
        CHECK( camera.curRadius() < before );
        NodePreviewWindow::ZoomCamera( camera, -3 );
        CHECK( camera.curRadius() > before );
        NodePreviewWindow::ZoomCamera( camera, 10000 );
        CHECK( camera.curRadius() == camera.minRadius() );
        NodePreviewWindow::ZoomCamera( camera, -10000 );
        CHECK( camera.curRadius() == camera.maxRadius() );
    }

    TEST_CASE( "Node Preview fits its subject at every panel shape and keeps the zoom", "[editor][camera]" )
    {
        constexpr F32 radius = 2.f;
        const float3 centre{ -7.f, 4.f, 2.f };
        Camera camera{ "preview-resize-camera-test", Camera::Mode::ORBIT };
        const F32 framedAspect = GENERATE( 0.4f, 1.f );
        camera.setProjection( framedAspect, 60.f, float2{ 0.1f, 1000.f } );
        NodePreviewWindow::UpdateCamera( camera, centre, radius, true );
        const F32 start   = camera.curRadius();
        const F32 closest = camera.minRadius() / start;
        const F32 zoom    = GENERATE_COPY( closest, 0.5f, 1.f, 10.f );
        camera.curRadius( start * zoom );

        for ( const F32 aspectRatio : { 3.f, 0.4f, 1.f, 8.f, framedAspect } )
        {
            CAPTURE( framedAspect, zoom, aspectRatio );
            NodePreviewWindow::ResizeCamera( camera, aspectRatio );
            NodePreviewWindow::UpdateCamera( camera, centre, radius, false );
            const F32 halfAngle = Angle::to_RADIANS( std::min( camera.snapshot()._fov, camera.getHorizontalFoV() ) ).value * 0.5f;
            CHECK( camera.curRadius() * std::sin( halfAngle ) == Catch::Approx( radius * 1.1f * zoom ).epsilon( 0.001f ) );
            CHECK( camera.snapshot()._zPlanes.max >= camera.curRadius() + radius );
        }
        CHECK( camera.curRadius() == Catch::Approx( start * zoom ).epsilon( 0.001f ) );
    }

    TEST_CASE( "Editor key routing keeps press and release together across focus changes", "[editor][input]" )
    {
        KeyRouting routing;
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

    TEST_CASE( "Node Preview mouse routing keys ownership by input device", "[editor][input][selection]" )
    {
        using enum Input::MouseButton;
        PreviewMouseRouting routing;
        constexpr U32 DEVICE_A = 0u;
        constexpr U32 DEVICE_B = 1u;

        REQUIRE( routing.route( MB_Left, true, true, false, DEVICE_A ) );
        CHECK( routing.owns( MB_Left, DEVICE_A ) );
        CHECK_FALSE( routing.owns( MB_Left, DEVICE_B ) );
        CHECK( routing.ownsAnyDevice( MB_Left ) );

        CHECK_FALSE( routing.route( MB_Left, true, false, false, DEVICE_B ) );
        CHECK_FALSE( routing.route( MB_Left, false, false, false, DEVICE_B ) );
        CHECK( routing.owns( MB_Left, DEVICE_A ) );

        REQUIRE( routing.route( MB_Right, true, true, false, DEVICE_B ) );
        CHECK( routing.owns( MB_Right, DEVICE_B ) );
        CHECK( routing.ownsMotion( DEVICE_B ) );
        CHECK_FALSE( routing.ownsMotion( 42u ) );
        REQUIRE( routing.route( MB_Right, true, true, false, DEVICE_A ) );
        REQUIRE( routing.route( MB_Right, false, false, false, DEVICE_A ) );
        CHECK( routing.ownsAnyDevice( MB_Right ) );
        CHECK_FALSE( routing.owns( MB_Right, DEVICE_A ) );
        CHECK( routing.ownsAnyDevice( MB_Right ) );

        routing.cancel();
        CHECK_FALSE( routing.anyOwned() );
        CHECK( routing.route( MB_Left, false, false, false, DEVICE_A ) );
        CHECK( routing.route( MB_Right, false, false, false, DEVICE_B ) );
    }

    TEST_CASE( "A modifier stays held until both of its keys are released", "[editor][input]" )
    {
        using Input::KeyCode;
        const auto [left, right, defaultModifier, macOSModifier] =
            GENERATE( table<KeyCode, KeyCode, ImGuiKey, ImGuiKey>( {
                { KeyCode::KC_LCONTROL, KeyCode::KC_RCONTROL, ImGuiMod_Ctrl,  ImGuiMod_Super },
                { KeyCode::KC_LSHIFT,   KeyCode::KC_RSHIFT,   ImGuiMod_Shift, ImGuiMod_Shift },
                { KeyCode::KC_LMENU,    KeyCode::KC_RMENU,    ImGuiMod_Alt,   ImGuiMod_Alt },
                { KeyCode::KC_LWIN,     KeyCode::KC_RWIN,     ImGuiMod_Super, ImGuiMod_Ctrl } } ) );
        const bool leftFirst = GENERATE( true, false );
        const bool macOSBehaviours = GENERATE( false, true );
        const ImGuiKey modifier = macOSBehaviours ? macOSModifier : defaultModifier;
        CAPTURE( to_U32( modifier ), leftFirst, macOSBehaviours );

        ImGuiContext* previousContext = ImGui::GetCurrentContext();
        ImGuiContext* context = ImGui::CreateContext();
        ImGui::SetCurrentContext( context );
        SCOPE_EXIT
        {
            ImGui::DestroyContext( context );
            ImGui::SetCurrentContext( previousContext );
        };
        ImGuiIO& io = ImGui::GetIO();
        io.IniFilename  = nullptr;
        io.BackendFlags |= ImGuiBackendFlags_RendererHasTextures;
        io.DisplaySize  = ImVec2( 100.f, 100.f );
        io.ConfigMacOSXBehaviors = macOSBehaviours;

        KeyRouting routing;
        const auto held = [&]( const KeyCode key, const bool pressed )
        {
            AddImGuiKeyEvent( io, key, pressed, routing );
            if ( pressed )
            {
                routing.markForwarded( to_U8( key ) );
            }
            auto consumed = routing.route( to_U8( key ), pressed, true );
            DIVIDE_UNUSED( consumed );
            ImGui::NewFrame();
            ImGui::EndFrame();
            return ( io.KeyMods & modifier ) != 0;
        };

        CHECK( held( left, true ) );
        CHECK( held( right, true ) );
        CHECK( held( leftFirst ? left : right, false ) );
        CHECK_FALSE( held( leftFirst ? right : left, false ) );
    }

    TEST_CASE( "The first click after the editor reopens counts, even if a button was held while it closed", "[editor][input]" )
    {
        if constexpr ( !Config::Build::ENABLE_EDITOR )
        {
            SKIP( "Requires an editor build" );
        }
        const bool pressSeen = GENERATE( false, true );
        const bool macOSBehaviours = GENERATE( false, true );
        CAPTURE( pressSeen, macOSBehaviours );

        ImGuiContext* previousContext = ImGui::GetCurrentContext();
        ImGuiContext* context = ImGui::CreateContext();
        ImGui::SetCurrentContext( context );
        SCOPE_EXIT
        {
            ImGui::DestroyContext( context );
            ImGui::SetCurrentContext( previousContext );
        };
        ImGuiIO& io = ImGui::GetIO();
        io.IniFilename  = nullptr;
        io.BackendFlags |= ImGuiBackendFlags_RendererHasTextures;
        io.DisplaySize  = ImVec2( 100.f, 100.f );
        io.ConfigMacOSXBehaviors = macOSBehaviours;

        const auto frame = []()
        {
            ImGui::NewFrame();
            ImGui::EndFrame();
        };

        io.AddMousePosEvent( 50.f, 50.f );
        frame();
        // On macOS, ImGui turns Ctrl + left click into a right click
        io.AddKeyEvent( ImGuiMod_Ctrl, true );
        io.AddMouseButtonEvent( ImGuiMouseButton_Left, true );
        io.AddKeyEvent( ImGuiKey_A, true );
        if ( pressSeen )
        {
            frame();
        }

        // Closed here, and both releases are lost
        ClearImGuiInput( io );
        frame();
        CHECK_FALSE( ImGui::IsAnyMouseDown() );
        CHECK_FALSE( ImGui::IsKeyDown( ImGuiKey_A ) );

        io.AddMouseButtonEvent( ImGuiMouseButton_Left, true );
        frame();
        CHECK( ImGui::IsMouseClicked( ImGuiMouseButton_Left ) );
    }

    TEST_CASE( "Number fields only take finite numbers", "[editor][input]" )
    {
        if constexpr ( !Config::Build::ENABLE_EDITOR )
        {
            SKIP( "Requires an editor build" );
        }
        enum class Field : U8
        {
            INPUT,
            INPUT_LOSING_FOCUS,
            DRAG,
            SLIDER,
            COLOUR
        };
        static constexpr F32 BEFORE = 2.f;
        const auto [text, expected] = GENERATE( table<const char*, F32>( { { "nan", BEFORE }, { "-inf", BEFORE }, { "1e39", BEFORE }, { "3.5", 3.5f } } ) );
        const Field field = GENERATE( Field::INPUT, Field::INPUT_LOSING_FOCUS, Field::DRAG, Field::SLIDER, Field::COLOUR );
        CAPTURE( text, to_base( field ) );

        ImGuiContext* previousContext = ImGui::GetCurrentContext();
        ImGuiContext* context = ImGui::CreateContext();
        ImGui::SetCurrentContext( context );
        SCOPE_EXIT
        {
            ImGui::DestroyContext( context );
            ImGui::SetCurrentContext( previousContext );
        };
        ImGuiIO& io = ImGui::GetIO();
        io.IniFilename  = nullptr;
        io.BackendFlags |= ImGuiBackendFlags_RendererHasTextures;
        io.DisplaySize  = ImVec2( 400.f, 200.f );
        io.ConfigMacOSXBehaviors = false; // Ctrl + click is a right click there

        FColour3 colour{ BEFORE, BEFORE, BEFORE };
        F32& value = colour.r;
        ImVec2 insideField{};
        bool changed = false;
        const auto frame = [&colour, &value, &insideField, &changed, field]
        {
            constexpr F32 MIN = 0.f;
            constexpr F32 MAX = 10.f;
            ImGui::NewFrame();
            ImGui::SetNextWindowPos( ImVec2( 0.f, 0.f ) );
            ImGui::SetNextWindowSize( ImVec2( 400.f, 200.f ) );
            ImGui::Begin( "Fields" );
            switch ( field )
            {
                case Field::INPUT:              changed |= Util::InputFloat( "##value", &value ); break;
                case Field::INPUT_LOSING_FOCUS: changed |= Util::InputFloat( "##value", &value, 0.f, 0.f, "%.3f", ImGuiInputTextFlags_EnterReturnsTrue ); break;
                case Field::DRAG:               changed |= Util::DragScalar( "##value", ImGuiDataType_Float, &value, 0.1f, &MIN, &MAX, "%.3f" ); break;
                case Field::SLIDER:             changed |= Util::SliderFloat( "##value", &value, MIN, MAX ); break;
                case Field::COLOUR:             changed |= Util::ColorEdit3( "##value", colour, ImGuiColorEditFlags_Float | ImGuiColorEditFlags_HDR ); break;
                default: break;
            }
            CHECK( std::isfinite( value ) );
            insideField = ImVec2( ImGui::GetItemRectMin().x + 10.f, ImGui::GetItemRectMin().y + 5.f );
            ImGui::End();
            ImGui::EndFrame();
        };

        frame();
        io.AddMousePosEvent( insideField.x, insideField.y );
        frame();
        io.AddKeyEvent( ImGuiMod_Ctrl, true );
        io.AddMouseButtonEvent( ImGuiMouseButton_Left, true );
        frame();
        io.AddMouseButtonEvent( ImGuiMouseButton_Left, false );
        io.AddKeyEvent( ImGuiMod_Ctrl, false );
        frame();
        frame();
        REQUIRE( io.WantTextInput );
        io.AddInputCharactersUTF8( text );
        frame();
        if ( field == Field::INPUT_LOSING_FOCUS )
        {
            io.AddMousePosEvent( 390.f, 190.f );
            frame();
            io.AddMouseButtonEvent( ImGuiMouseButton_Left, true );
        }
        else
        {
            io.AddKeyEvent( ImGuiKey_Enter, true );
        }
        frame();
        frame();
        frame();
        CHECK_FALSE( io.WantTextInput );
        CHECK( value == expected );
        CHECK( changed == ( expected != BEFORE && field != Field::INPUT_LOSING_FOCUS ) );
    }

    TEST_CASE( "Dragging a panel border lists the size of every panel it touches", "[editor]" )
    {
        if constexpr ( !Config::Build::ENABLE_EDITOR )
        {
            SKIP( "Requires an editor build" );
        }
        ImGuiContext* previousContext = ImGui::GetCurrentContext();
        ImGuiContext* context = ImGui::CreateContext();
        ImGui::SetCurrentContext( context );
        SCOPE_EXIT
        {
            ImGui::DestroyContext( context );
            ImGui::SetCurrentContext( previousContext );
        };
        ImGuiIO& io = ImGui::GetIO();
        io.IniFilename  = nullptr;
        io.BackendFlags |= ImGuiBackendFlags_RendererHasTextures;
        io.ConfigFlags  |= ImGuiConfigFlags_DockingEnable;
        io.DisplaySize  = ImVec2( 1000.f, 600.f );

        ImGuiID top    = 0u;
        ImGuiID bottom = 0u;
        ImGuiID right  = 0u;
        std::string tooltip;
        const auto frame = [&io, &top, &bottom, &right, &tooltip, context]()
        {
            ImGui::NewFrame();
            ImGui::SetNextWindowPos( ImVec2( 0.f, 0.f ) );
            ImGui::SetNextWindowSize( io.DisplaySize );
            ImGui::Begin( "Host", nullptr, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoDocking | ImGuiWindowFlags_NoBringToFrontOnFocus );
            const ImGuiID dockspace = ImGui::GetID( "Dockspace" );
            if ( top == 0u )
            {
                ImGui::DockBuilderAddNode( dockspace, ImGuiDockNodeFlags_DockSpace );
                ImGui::DockBuilderSetNodeSize( dockspace, io.DisplaySize );
                ImGui::DockBuilderSplitNode( dockspace, ImGuiDir_Left, 0.4f, &top, &right );
                ImGui::DockBuilderSplitNode( top, ImGuiDir_Down, 0.3f, &bottom, &top );
                ImGui::DockBuilderDockWindow( "Top", top );
                ImGui::DockBuilderDockWindow( "Bottom", bottom );
                ImGui::DockBuilderDockWindow( "Right", right );
                ImGui::DockBuilderFinish( dockspace );
            }
            ImGui::DockSpace( dockspace );
            for ( const char* name : { "Top", "Bottom", "Right" } )
            {
                ImGui::Begin( name );
                ImGui::End();
            }
            ImGui::SetNextWindowPos( ImVec2( 600.f, 200.f ), ImGuiCond_FirstUseEver );
            ImGui::SetNextWindowSize( ImVec2( 200.f, 150.f ), ImGuiCond_FirstUseEver );
            ImGui::Begin( "Floating" );
            ImGui::End();

            ImGui::LogToBuffer();
            DockedWindow::DrawResizeTooltip();
            tooltip = context->LogBuffer.c_str();
            ImGui::LogFinish();
            ImGui::End();
            ImGui::EndFrame();
        };
        const auto drag = [&io, &frame, &tooltip]( const ImVec2 from, const ImVec2 to )
        {
            io.AddMouseButtonEvent( ImGuiMouseButton_Left, false );
            io.AddMousePosEvent( from.x, from.y );
            frame();
            frame();
            CHECK( tooltip.find( " x " ) == std::string::npos );
            io.AddMouseButtonEvent( ImGuiMouseButton_Left, true );
            frame();
            io.AddMousePosEvent( to.x, to.y );
            frame();
            frame();
            frame();
        };
        const auto lists = []( const char* name, const ImVec2 size )
        {
            return Catch::Matchers::ContainsSubstring( Util::StringFormat( "{} | {:.0f} x {:.0f}", name, size.x, size.y ).c_str() );
        };
        const auto nodeSize = []( const ImGuiID id ) { return ImGui::DockBuilderGetNode( id )->Size; };

        frame();
        frame();
        const ImVec2 topSize   = nodeSize( top );
        const ImRect topBounds = ImGui::DockBuilderGetNode( top )->Rect();

        drag( ImVec2( topBounds.Max.x + 1.f, 100.f ), ImVec2( topBounds.Max.x + 51.f, 100.f ) );
        CHECK( nodeSize( top ).x == topSize.x + 50.f );
        CHECK_THAT( tooltip, lists( "Top", nodeSize( top ) ) );
        CHECK_THAT( tooltip, lists( "Bottom", nodeSize( bottom ) ) );
        CHECK_THAT( tooltip, lists( "Right", nodeSize( right ) ) );

        drag( ImVec2( 100.f, topBounds.Max.y + 1.f ), ImVec2( 100.f, topBounds.Max.y - 39.f ) );
        CHECK( nodeSize( top ).y == topSize.y - 40.f );
        CHECK_THAT( tooltip, lists( "Top", nodeSize( top ) ) );
        CHECK_THAT( tooltip, lists( "Bottom", nodeSize( bottom ) ) );
        CHECK( tooltip.find( "Right" ) == std::string::npos );

        drag( ImVec2( 799.f, 275.f ), ImVec2( 829.f, 275.f ) );
        const ImVec2 floatingSize = ImGui::FindWindowByName( "Floating" )->Size;
        CHECK( floatingSize.x == 230.f );
        CHECK_THAT( tooltip, lists( "Floating", floatingSize ) );
        CHECK( tooltip.find( "Top" ) == std::string::npos );
    }

    TEST_CASE( "A collapsed window that asks for the focus shows its contents", "[editor]" )
    {
        if constexpr ( !Config::Build::ENABLE_EDITOR )
        {
            SKIP( "Requires an editor build" );
        }
        ImGuiContext* previousContext = ImGui::GetCurrentContext();
        ImGuiContext* context = ImGui::CreateContext();
        ImGui::SetCurrentContext( context );
        SCOPE_EXIT
        {
            ImGui::DestroyContext( context );
            ImGui::SetCurrentContext( previousContext );
        };
        ImGuiIO& io = ImGui::GetIO();
        io.IniFilename  = nullptr;
        io.BackendFlags |= ImGuiBackendFlags_RendererHasTextures;
        io.ConfigFlags  |= ImGuiConfigFlags_DockingEnable;
        io.DisplaySize  = ImVec2( 1000.f, 600.f );

        bool pending = false;
        const auto showsContents = [&pending]()
        {
            ImGui::NewFrame();
            const bool open = ImGui::Begin( "Floating" );
            DockedWindow::FocusOnFirstDraw( pending );
            ImGui::End();
            ImGui::EndFrame();
            return open;
        };
        showsContents();
        ImGui::SetWindowCollapsed( "Floating", true );
        showsContents();
        REQUIRE_FALSE( showsContents() );

        pending = true;
        showsContents();
        CHECK( showsContents() );
        CHECK_FALSE( pending );
    }

    TEST_CASE( "Undo and redo shortcuts follow the editing state, not keyboard focus", "[editor][input]" )
    {
        using EditorShortcuts::HistoryAction;
        using EditorShortcuts::HistoryShortcut;
        constexpr U16 leftCtrl = to_base( Input::KeyModifier::LCTRL );
        constexpr U16 rightCtrl = to_base( Input::KeyModifier::RCTRL );
        constexpr U16 shift = to_base( Input::KeyModifier::LSHIFT );

        CHECK( HistoryShortcut( Input::KeyCode::KC_Z, leftCtrl, true, true ) == HistoryAction::UNDO );
        CHECK( HistoryShortcut( Input::KeyCode::KC_Y, rightCtrl, true, true ) == HistoryAction::REDO );
        CHECK( HistoryShortcut( Input::KeyCode::KC_Z, to_U16( leftCtrl | shift ), true, true ) == HistoryAction::UNDO );

        // Releases, plain letters, other Ctrl chords, AltGr and play mode leave the key to its normal owner
        CHECK( HistoryShortcut( Input::KeyCode::KC_Z, leftCtrl, false, true ) == HistoryAction::NONE );
        CHECK( HistoryShortcut( Input::KeyCode::KC_Z, 0u, true, true ) == HistoryAction::NONE );
        CHECK( HistoryShortcut( Input::KeyCode::KC_Z, shift, true, true ) == HistoryAction::NONE );
        CHECK( HistoryShortcut( Input::KeyCode::KC_X, leftCtrl, true, true ) == HistoryAction::NONE );
        CHECK( HistoryShortcut( Input::KeyCode::KC_Z, leftCtrl, true, false ) == HistoryAction::NONE );
        CHECK( HistoryShortcut( Input::KeyCode::KC_Y, rightCtrl, true, false ) == HistoryAction::NONE );
        CHECK( HistoryShortcut( Input::KeyCode::KC_Z, to_U16( leftCtrl | to_base( Input::KeyModifier::RALT ) ), true, true ) == HistoryAction::NONE );
    }

    TEST_CASE( "Held keys keep their owner while the editor is closed and after it reopens", "[editor][input]" )
    {
        KeyRouting routing;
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

    TEST_CASE( "Repeats of a key only act for the consumer that took the press", "[editor][input]" )
    {
        KeyRouting routing;
        constexpr U8 typed = 17u;
        constexpr U8 speed = 18u;

        // Typed into an edit box that then loses the focus while the key is still down
        CHECK( routing.mayAct(typed, false) );
        CHECK_FALSE( routing.route(typed, true, false) );
        CHECK_FALSE( routing.mayAct(typed, true) );
        CHECK_FALSE( routing.route(typed, true, true) );
        CHECK_FALSE( routing.mayAct(typed, true) );
        CHECK_FALSE( routing.route(typed, false, true) );
        CHECK( routing.mayAct(typed, false) );

        // Taken by the editor: it goes on acting, and the repeats and the release stay out of the game
        CHECK( routing.route(speed, true, true) );
        CHECK( routing.mayAct(speed, true) );
        CHECK( routing.route(speed, true, false) );
        CHECK( routing.route(speed, false, false) );
        CHECK_FALSE( routing.mayAct(speed, true) );
    }

    TEST_CASE( "Keys pressed or released while the editor is locked out keep their owner", "[editor][input]" )
    {
        KeyRouting routing;
        constexpr U8 fly   = 17u;
        constexpr U8 typed = 18u;

        // Pressed during a selection rectangle: the repeats and the release after it are still the scene's
        CHECK_FALSE( routing.routeWhileClosed(fly, true) );
        CHECK_FALSE( routing.mayAct(fly, true) );
        CHECK_FALSE( routing.route(fly, true, true) );
        CHECK_FALSE( routing.route(fly, false, true) );

        // Taken by the editor and released during the rectangle: the next press has no owner yet
        CHECK( routing.route(typed, true, true) );
        routing.markForwarded(typed);
        CHECK( routing.forwardedPress(typed) );
        CHECK( routing.routeWhileClosed(typed, false) );
        CHECK_FALSE( routing.consumedPress(typed) );
        CHECK_FALSE( routing.route(typed, true, false) );
        CHECK_FALSE( routing.forwardedPress(typed) );
        CHECK_FALSE( routing.route(typed, false, true) );
    }

    TEST_CASE( "A key released while its consumer is locked out does not swallow the next press", "[gui][input]" )
    {
        KeyRouting routing;
        constexpr U8 typed = 17u;
        constexpr U8 game = 18u;

        // Typed into an edit box and still held when a drag selection takes the input
        CHECK( routing.route(typed, true, true) );
        CHECK( routing.routeWhileClosed(typed, true) );
        CHECK( routing.routeWhileClosed(typed, false) );

        // After the drag, and with the box no longer focused, the next press and its release are the game's
        CHECK_FALSE( routing.route(typed, true, false) );
        CHECK_FALSE( routing.route(typed, false, true) );

        // Pressed during the drag: still the game's if an edit box gains focus before the release
        CHECK_FALSE( routing.routeWhileClosed(game, true) );
        CHECK_FALSE( routing.route(game, true, true) );
        CHECK_FALSE( routing.route(game, false, true) );
    }
}
