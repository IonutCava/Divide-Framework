// Copyright (c) 2026 DIVIDE-Studio
#include "TemporaryDirectory.h"

#include "Platform/File/Headers/FileUpdateMonitor.h"

#include <map>

// macOS has its own watcher code, which these tests were not run with
#if !defined(IS_MACOS_BUILD)

namespace Divide
{
    namespace
    {
        constexpr U32 MAX_UPDATES = 500u;

        struct ChangeCounter
        {
            [[nodiscard]] size_t operator[]( const std::string& directory ) const
            {
                const auto it = _changes.find( directory );
                return it == _changes.end() ? 0u : it->second;
            }

            std::map<std::string, size_t> _changes;
            std::string _lastFile;
            DELEGATE<void, std::string_view> _onChange;
            UpdateListener _listener{ [this]( const std::string_view directory, const std::string_view file, [[maybe_unused]] const FileUpdateEvent event )
            {
                if ( _onChange )
                {
                    _onChange( directory );
                }
                _lastFile = file;
                ++_changes[std::string{ directory }]; // The name has to outlive a removed watch
            } };
        };

        struct MissedChangeCounter final : FW::FileWatchListener
        {
            void handleFileAction( [[maybe_unused]] const FW::WatchID watchID,
                                   [[maybe_unused]] const FW::String& directory,
                                   const FW::String& fileName,
                                   [[maybe_unused]] const FW::Action action ) override
            {
                _lastFile = fileName;
            }

            void handleMissedChanges( [[maybe_unused]] const FW::WatchID watchID,
                                      [[maybe_unused]] const FW::String& directory ) override
            {
                ++_missed;
            }

            std::string _lastFile;
            size_t _missed = 0u;
        };

        [[nodiscard]] std::string MakeDirectory( const TemporaryDirectory& root, const std::string_view name )
        {
            const ResourcePath path = root._path / name;
            REQUIRE( createDirectory( path ) == FileError::NONE );
            return path.string().c_str();
        }

        /// Adds a file and gives the system time to report it
        void AddFile( const std::string& directory, const std::string_view fileName )
        {
            WriteBinary( ResourcePath{ directory }, fileName, "x" );
            std::this_thread::sleep_for( std::chrono::milliseconds( 5 ) );
        }

        void UpdateUntil( FW::FileWatcher& watcher, const DELEGATE<bool>& isDone )
        {
            for ( U32 i = 0u; i < MAX_UPDATES && !isDone(); ++i )
            {
                watcher.update();
                std::this_thread::sleep_for( std::chrono::milliseconds( 2 ) );
            }
            REQUIRE( isDone() );
        }
    } // namespace

    TEST_CASE( "Directory watches can be removed while files change", "[file_watcher]" )
    {
        const TemporaryDirectory root{ "file-watcher" };
        const std::string removed[] = { MakeDirectory( root, "a" ), MakeDirectory( root, "b" ), MakeDirectory( root, "c" ) };
        const std::string kept = MakeDirectory( root, "kept" );

        ChangeCounter counter;
        FW::FileWatcher watcher;
        watcher.addWatch( kept, &counter._listener );

        for ( U32 round = 0u; round < 20u; ++round )
        {
            const std::string suffix = std::to_string( round );
            for ( const std::string& directory : removed )
            {
                watcher.addWatch( directory, &counter._listener );
            }

            // The first change is ready to be passed on, the second one follows it
            for ( const char* prefix : { "first", "second" } )
            {
                for ( const std::string& directory : removed )
                {
                    AddFile( directory, prefix + suffix );
                }
            }

            if ( round % 2u == 1u )
            {
                watcher.update();
            }

            for ( const std::string& directory : removed )
            {
                watcher.removeWatch( directory );
            }

            const auto before = counter._changes;
            for ( const std::string& directory : removed )
            {
                AddFile( directory, "late" + suffix );
            }
            AddFile( kept, suffix );
            UpdateUntil( watcher, [&]() { return counter._lastFile == suffix; } );

            for ( const std::string& directory : removed )
            {
                const auto it = before.find( directory );
                CHECK( counter[directory] == ( it == before.end() ? 0u : it->second ) );
            }
            counter._changes.clear();
        }

        // The watcher ends with changes that nobody asked for
        AddFile( kept, "last" );
    }

    TEST_CASE( "A directory watch goes on after more changes than it can hold", "[file_watcher]" )
    {
        const TemporaryDirectory root{ "file-watcher" };
        const std::string directory = MakeDirectory( root, "a" );

        MissedChangeCounter counter;
        FW::FileWatcher watcher;
        watcher.addWatch( directory, &counter );

        // About three times the 32 KB that Windows gets
        const std::string longName( 100u, 'x' );
        for ( U32 i = 0u; i < 400u; ++i )
        {
            WriteBinary( ResourcePath{ directory }, longName + std::to_string( i ), "x" );
        }

        U32 lateFiles = 0u;
        UpdateUntil( watcher, [&]()
        {
            if ( counter._lastFile.starts_with( "late" ) )
            {
                return true;
            }
            AddFile( directory, "late" + std::to_string( lateFiles++ ) );
            return false;
        } );
#if defined(IS_WINDOWS_BUILD)
        CHECK( counter._missed > 0u );
#endif //IS_WINDOWS_BUILD
    }

    TEST_CASE( "A file listener can remove its own directory watch", "[file_watcher]" )
    {
        const TemporaryDirectory root{ "file-watcher" };
        const std::string directory = MakeDirectory( root, "a" );

        ChangeCounter counter;
        FW::FileWatcher watcher;
        counter._onChange = [&watcher]( const std::string_view name ) { watcher.removeWatch( std::string{ name } ); };
        watcher.addWatch( directory, &counter._listener );

        AddFile( directory, "first" );
        AddFile( directory, "second" );
        UpdateUntil( watcher, [&]() { return counter[directory] > 0u; } );

        AddFile( directory, "late" );
        watcher.update();
        CHECK( counter[directory] == 1u );
    }

    TEST_CASE( "A file listener can remove another directory watch", "[file_watcher]" )
    {
        const TemporaryDirectory root{ "file-watcher" };
        const std::string a = MakeDirectory( root, "a" );
        const std::string b = MakeDirectory( root, "b" );

        ChangeCounter counter;
        FW::FileWatcher watcher;
        counter._onChange = [&]( const std::string_view name ) { watcher.removeWatch( name == a ? b : a ); };
        watcher.addWatch( a, &counter._listener );
        watcher.addWatch( b, &counter._listener );

        AddFile( a, "file" );
        AddFile( b, "file" );
        UpdateUntil( watcher, [&]() { return counter[a] + counter[b] > 0u; } );

        AddFile( a, "late" );
        AddFile( b, "late" );
        watcher.update();
        CHECK( ( counter[a] == 0u ) != ( counter[b] == 0u ) );
    }

#if defined(IS_WINDOWS_BUILD)
    TEST_CASE( "A file listener can use another watcher that is being destroyed", "[file_watcher]" )
    {
        const TemporaryDirectory root{ "file-watcher" };
        const std::string a = MakeDirectory( root, "a" );
        const std::string b = MakeDirectory( root, "b" );

        ChangeCounter counter;
        FW::FileWatcher watcher;
        watcher.addWatch( a, &counter._listener );

        // Only the destructor of the other watcher waits here, so only it can pass the change on
        for ( U32 i = 0u; i < MAX_UPDATES && counter[a] == 0u; ++i )
        {
            auto destroyed = std::make_unique<FW::FileWatcher>();
            destroyed->addWatch( b, &counter._listener );
            counter._onChange = [&b, other = destroyed.get()]( [[maybe_unused]] const std::string_view name ) { other->removeWatch( b ); };

            AddFile( a, std::to_string( i ) );
            destroyed.reset();
            counter._onChange = {};
        }
        CHECK( counter[a] > 0u );
        CHECK( counter[b] == 0u );
    }
#endif //IS_WINDOWS_BUILD
} // namespace Divide

#endif //!IS_MACOS_BUILD
