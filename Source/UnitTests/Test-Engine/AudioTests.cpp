// Copyright (c) 2026 DIVIDE-Studio

#include "UnitTests/unitTestCommon.h"
#include "UnitTests/Test-Engine/KernelTestAccess.h"
#include "Core/Headers/Application.h"
#include "Core/Headers/Configuration.h"
#include "Core/Headers/Kernel.h"
#include "Core/Headers/PlatformContext.h"
#include "Core/Resources/Headers/ResourceCache.h"
#include "GUI/Headers/GUIConsoleCommandParser.h"
#include "Platform/Audio/Headers/AudioDescriptor.h"
#include "Platform/Audio/Headers/SFXDevice.h"
#include "Platform/Audio/sdl_mixer/Headers/SDLWrapper.h"
#include "Platform/File/Headers/FileManagement.h"

#include <SDL3/SDL.h>

#include <fstream>

namespace Divide
{
    namespace Attorney
    {
        class MusicRemovalTestAccess
        {
        public:
            static bool HasCurrentPlaylist(const SFXDevice& sfx)
            {
                return !sfx._currentPlaylist.second.empty();
            }

            static bool HasCachedMusic(const SFXDevice& sfx, const Handle<AudioDescriptor> music)
            {
                const auto& backend = static_cast<const SDL_API&>(*sfx._api);
                const auto entry = backend._musicMap.find(to_U32(music));
                return entry != backend._musicMap.end() && entry->second._audio != nullptr;
            }

            static bool HasTrackAudio(const SFXDevice& sfx)
            {
                const auto& backend = static_cast<const SDL_API&>(*sfx._api);
                return MIX_GetTrackAudio(backend._activeSong) != nullptr;
            }

            static bool IsTrackPlaying(const SFXDevice& sfx)
            {
                const auto& backend = static_cast<const SDL_API&>(*sfx._api);
                return MIX_TrackPlaying(backend._activeSong);
            }

            static bool StartAudioFrame( SFXDevice& sfx )
            {
                return sfx.frameStarted( FrameEvent{} );
            }

            static void StopBackendMusic( SFXDevice& sfx )
            {
                static_cast<SDL_API&>( *sfx._api ).stopMusic();
            }
        };
    }

    namespace
    {
        struct AudioDriverScope
        {
            /// Without a name, SDL picks the driver
            explicit AudioDriverScope( const char* driver )
            {
                const char* previous = SDL_GetHint( SDL_HINT_AUDIO_DRIVER );
                _hadPrevious = previous != nullptr;
                if ( _hadPrevious )
                {
                    _previous = previous;
                }
                if ( driver != nullptr )
                {
                    SDL_SetHint( SDL_HINT_AUDIO_DRIVER, driver );
                }
                else
                {
                    SDL_ResetHint( SDL_HINT_AUDIO_DRIVER );
                }
            }

            ~AudioDriverScope()
            {
                if ( _hadPrevious )
                {
                    SDL_SetHint( SDL_HINT_AUDIO_DRIVER, _previous.c_str() );
                }
                else
                {
                    SDL_ResetHint( SDL_HINT_AUDIO_DRIVER );
                }
            }

            std::string _previous;
            bool _hadPrevious{ false };
        };

        void WriteSilentWav( const std::filesystem::path& path )
        {
            constexpr U32 sampleRate = 44100u;
            constexpr U32 dataSize = sampleRate * 2u;
            const auto write32 = [&]( std::ofstream& out, const U32 v ) { out.write( reinterpret_cast<const char*>(&v), 4 ); };
            const auto write16 = [&]( std::ofstream& out, const U16 v ) { out.write( reinterpret_cast<const char*>(&v), 2 ); };

            std::ofstream out( path, std::ios::binary | std::ios::trunc );
            out.write( "RIFF", 4 );
            write32( out, 36u + dataSize );
            out.write( "WAVEfmt ", 8 );
            write32( out, 16u );
            write16( out, 1u );
            write16( out, 1u );
            write32( out, sampleRate );
            write32( out, sampleRate * 2u );
            write16( out, 2u );
            write16( out, 16u );
            out.write( "data", 4 );
            write32( out, dataSize );
            const std::string silence( dataSize, '\0' );
            out.write( silence.data(), to_I64( silence.size() ) );
            out.close();
            REQUIRE( out.good() );
        }

        enum class TeardownMode : U8
        {
            Playing,
            Paused,
            SimulationPaused,
            StartupPlayback,
            StartupCancelled,
            StartupMissingFile,
            RemovePlaying,
            ConsoleMusic,
        };

        // Drives the production shutdown path: PlatformContext::terminate resets its owning pointer to the SFXDevice,
        // which nulls context.sfx() before ~SFXDevice closes the backend while music is still active.
        void RunTeardown( const char* driver, const char* wavName, const bool expectInitSuccess, const TeardownMode mode )
        {
            platformInitRunListener::PlatformInit();
            const platformInitRunListener::LocalizationScope localization{};
            const AudioDriverScope audioDriver( driver );

            const auto suffix = std::chrono::steady_clock::now().time_since_epoch().count();
            const auto directory = getTemporaryDirectory().fileSystemPath() / ("divide-audio-fixture-" + std::to_string( suffix ));
            const auto editorDirectory = directory / "Editor";
            REQUIRE( createDirectory( ResourcePath{ editorDirectory } ) == FileError::NONE );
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
            bool terminated = false;
            SCOPE_EXIT
            {
                Attorney::KernelTestAccess::ReleaseUninitializedManagers( kernel );
                if ( !terminated )
                {
                    context.terminate();
                }
            };
            TaskPool& loader = context.taskPool( TaskPoolType::ASSET_LOADER );
            REQUIRE( loader.init( 1u ) );
            SCOPE_EXIT
            {
                loader.shutdown();
            };
            InitConditionalWait( context );
            ResourceCache::Init( RenderAPI::None, context );
            SCOPE_EXIT
            {
                ResourceCache::Stop();
            };

            const std::filesystem::path wav = directory / wavName;
            REQUIRE( createDirectory( ResourcePath{ wav.parent_path() } ) == FileError::NONE );
            SCOPE_EXIT
            {
                const FileError removeError = deleteFile( ResourcePath{ wav } );
                DIVIDE_UNUSED( removeError );
            };
            if ( mode != TeardownMode::StartupMissingFile )
            {
                WriteSilentWav( wav );
            }

            ResourceDescriptor<AudioDescriptor> descriptor{ "audio-teardown-music" };
            descriptor.waitForReady( true );
            Handle<AudioDescriptor> music = CreateResource( descriptor );
            REQUIRE( music != INVALID_HANDLE<AudioDescriptor> );
            SCOPE_EXIT
            {
                DestroyResource( music );
                ResourceCache::OnFrameStart();
            };
            ResourcePtr<AudioDescriptor> musicPtr = Get( music );
            REQUIRE( musicPtr != nullptr );
            musicPtr->setAudioFile( ResourcePath{ wav.string() } );
            musicPtr->isLooping( true );

            SFXDevice& sfx = context.sfx();
            sfx.apiID( SFXDevice::AudioAPI::SDL );
            const ErrorCode initResult = sfx.initAudioAPI();
            if ( expectInitSuccess )
            {
                REQUIRE( initResult == ErrorCode::NO_ERR );
                if ( mode == TeardownMode::StartupPlayback || mode == TeardownMode::StartupCancelled || mode == TeardownMode::StartupMissingFile )
                {
                    using Access = Attorney::MusicRemovalTestAccess;
                    sfx.setMusicPlaybackReady( false );
                    sfx.addMusic( 0u, music );
                    REQUIRE( sfx.playMusic( 0u ) );
                    CHECK( Access::HasCachedMusic( sfx, music ) == ( mode != TeardownMode::StartupMissingFile ) );
                    REQUIRE( Access::StartAudioFrame( sfx ) );
                    CHECK_FALSE( Access::IsTrackPlaying( sfx ) );

                    if ( mode == TeardownMode::StartupPlayback )
                    {
                        REQUIRE( deleteFile( ResourcePath{ wav } ) == FileError::NONE );
                    }
                    else if ( mode == TeardownMode::StartupCancelled )
                    {
                        sfx.stopMusic();
                    }
                    else if ( mode == TeardownMode::StartupMissingFile )
                    {
                        WriteSilentWav( wav );
                    }

                    Attorney::KernelTestAccess::PresentStartupScene( kernel );
                    CHECK_FALSE( Access::IsTrackPlaying( sfx ) );
                    REQUIRE( Access::StartAudioFrame( sfx ) );
                    CHECK( Access::IsTrackPlaying( sfx ) == ( mode == TeardownMode::StartupPlayback ) );
                    Access::StopBackendMusic( sfx );
                    REQUIRE( Access::StartAudioFrame( sfx ) );
                    CHECK_FALSE( Access::IsTrackPlaying( sfx ) );

                    if ( mode == TeardownMode::StartupMissingFile )
                    {
                        REQUIRE( sfx.playMusic( 0u ) );
                        CHECK( Access::IsTrackPlaying( sfx ) );
                    }

                    terminated = true;
                    context.terminate();
                    return;
                }
                if ( mode == TeardownMode::ConsoleMusic )
                {
                    const ResourcePath previousAssets = Paths::g_assetsLocation;
                    const ResourcePath previousMusic  = Paths::g_musicLocation;
                    SCOPE_EXIT
                    {
                        Paths::g_assetsLocation = previousAssets;
                        Paths::g_musicLocation  = previousMusic;
                    };
                    Paths::g_assetsLocation = ResourcePath{ directory };
                    Paths::g_musicLocation  = ResourcePath{ wav.parent_path() };
                    GUIConsoleCommandParser parser{ context };
                    REQUIRE( parser.processCommand( "/playsound music/Console Track.wav" ) );
                    REQUIRE( Attorney::MusicRemovalTestAccess::HasTrackAudio( sfx ) );
                    return;
                }
                if ( mode == TeardownMode::SimulationPaused )
                {
                    sfx.setSimulationPaused( true );
                    sfx.playSound( music );
                    CHECK( musicPtr->dirty() );

                    sfx.setSimulationPaused( false );
                    sfx.playSound( music );
                    REQUIRE_FALSE( musicPtr->dirty() );

                    sfx.setSimulationPaused( true );
                }
                sfx.addMusic( 0u, music );
                REQUIRE( sfx.playMusic( 0u ) );
                if ( mode == TeardownMode::RemovePlaying )
                {
                    using Access = Attorney::MusicRemovalTestAccess;
                    REQUIRE( Access::HasCurrentPlaylist( sfx ) );
                    REQUIRE( Access::HasCachedMusic( sfx, music ) );
                    REQUIRE( Access::IsTrackPlaying( sfx ) );
                    sfx.removeMusic( music );
                    CHECK_FALSE( Access::HasCurrentPlaylist( sfx ) );
                    CHECK_FALSE( Access::HasCachedMusic( sfx, music ) );
                    CHECK_FALSE( Access::HasTrackAudio( sfx ) );
                    CHECK_FALSE( Access::IsTrackPlaying( sfx ) );
                    CHECK( sfx.musicTrackCount( 0u ) == 0u );

                    sfx.addMusic( 0u, music );
                    REQUIRE( sfx.playMusic( 0u ) );
                    CHECK( Access::HasCachedMusic( sfx, music ) );
                    CHECK( Access::IsTrackPlaying( sfx ) );
                }
                if ( mode == TeardownMode::Paused )
                {
                    sfx.pauseMusic();
                }
            }
            else
            {
                REQUIRE( initResult != ErrorCode::NO_ERR );
            }

            terminated = true;
            context.terminate();
            SUCCEED();
        }

        struct FakeDescriptor
        {
            bool _dirty = true;
            [[nodiscard]] bool dirty() const noexcept { return _dirty; }
            void clean() noexcept { _dirty = false; }
        };

        struct FakeLoader
        {
            int _clip = 0;
            bool _available = false;
            U32 _loads = 0u;
            U32 _reportedFailures = 0u;
            U32 _releases = 0u;

            [[nodiscard]] bool ensure( FakeDescriptor& descriptor, int*& audio, bool& failureReported )
            {
                return EnsureAudioLoaded( descriptor, audio, failureReported,
                                          [this]( const bool reportErrors ) -> int*
                                          {
                                              ++_loads;
                                              if ( _available )
                                              {
                                                  return &_clip;
                                              }
                                              if ( reportErrors )
                                              {
                                                  ++_reportedFailures;
                                              }
                                              return nullptr;
                                          },
                                          [this]( int* )
                                          {
                                              ++_releases;
                                          } );
            }
        };
    }

    TEST_CASE( "A loaded clip is cached until its descriptor changes", "[audio]" )
    {
        FakeDescriptor descriptor;
        FakeLoader loader{ ._available = true };
        int* audio = nullptr;
        bool failureReported = false;

        CHECK( loader.ensure( descriptor, audio, failureReported ) );
        CHECK( loader.ensure( descriptor, audio, failureReported ) );
        CHECK( loader._loads == 1u );
        CHECK_FALSE( descriptor.dirty() );

        descriptor._dirty = true;
        CHECK( loader.ensure( descriptor, audio, failureReported ) );
        CHECK( loader._loads == 2u );
        CHECK( loader._releases == 1u );
    }

    TEST_CASE( "A missing clip is retried every time but reported once", "[audio]" )
    {
        FakeDescriptor descriptor;
        FakeLoader loader;
        int* audio = nullptr;
        bool failureReported = false;

        for ( U8 i = 0u; i < 3u; ++i )
        {
            CHECK_FALSE( loader.ensure( descriptor, audio, failureReported ) );
        }
        CHECK( loader._loads == 3u );
        CHECK( loader._reportedFailures == 1u );
        CHECK_FALSE( descriptor.dirty() );

        loader._available = true;
        CHECK( loader.ensure( descriptor, audio, failureReported ) );
        CHECK_FALSE( failureReported );
        CHECK( loader._loads == 4u );
    }

    TEST_CASE( "A changed descriptor reports its next load failure again", "[audio]" )
    {
        FakeDescriptor descriptor;
        FakeLoader loader;
        int* audio = nullptr;
        bool failureReported = false;

        CHECK_FALSE( loader.ensure( descriptor, audio, failureReported ) );
        CHECK_FALSE( loader.ensure( descriptor, audio, failureReported ) );
        CHECK( loader._reportedFailures == 1u );

        descriptor._dirty = true;
        CHECK_FALSE( loader.ensure( descriptor, audio, failureReported ) );
        CHECK( loader._reportedFailures == 2u );
        CHECK( loader._releases == 0u );
    }

    TEST_CASE( "Destroying the device while music plays does not touch the platform context", "[audio]" )
    {
        RunTeardown( "dummy", "divide-audio-teardown-playing.wav", true, TeardownMode::Playing );
    }

    TEST_CASE( "Destroying the device while music is paused does not touch the platform context", "[audio]" )
    {
        RunTeardown( "dummy", "divide-audio-teardown-paused.wav", true, TeardownMode::Paused );
    }

    TEST_CASE( "The console recognises the Music folder regardless of case and preserves spaces in the file name", "[audio][console]" )
    {
        RunTeardown( "dummy", "Music/Console Track.wav", true, TeardownMode::ConsoleMusic );
    }

    TEST_CASE( "One-shot sound requests are processed only while simulation playback is active", "[audio]" )
    {
        RunTeardown( "dummy", "divide-audio-simulation-paused.wav", true, TeardownMode::SimulationPaused );
    }

    TEST_CASE( "Audio starts and plays with or without a sound device", "[audio]" )
    {
        // Machines without a sound device, such as most build agents and hosts, play in silence
        RunTeardown( nullptr, "divide-audio-any-device.wav", true, TeardownMode::Playing );
    }

    TEST_CASE( "Audio plays in silence if the sound driver has no working device", "[audio]" )
    {
        platformInitRunListener::PlatformInit();
        const AudioDriverScope previousDriver( nullptr );

        // SDL reads the driver hint only when nobody holds its audio subsystem. An earlier test that kept it would spoil this one
        REQUIRE( SDL_WasInit( SDL_INIT_AUDIO ) == 0u );

        // Keep the failing driver until the fallback asks for another one, which is when a real driver would stop
        bool fellBack = false;
        const auto onDriverHint = []( void* userData, const char*, const char*, const char* newValue )
        {
            bool& fellBackInOut = *static_cast<bool*>( userData );
            if ( !fellBackInOut && newValue != nullptr && std::string_view{ newValue } == "dummy" )
            {
                fellBackInOut = true;
                SDL_QuitSubSystem( SDL_INIT_AUDIO );
            }
        };
        SCOPE_EXIT
        {
            SDL_RemoveHintCallback( SDL_HINT_AUDIO_DRIVER, onDriverHint, &fellBack );
            SDL_ResetHint( SDL_HINT_AUDIO_DISK_OUTPUT_FILE );
            if ( !fellBack )
            {
                SDL_QuitSubSystem( SDL_INIT_AUDIO );
            }
        };

        // The disk driver starts, but its only device cannot open a file in a folder that does not exist
        SDL_SetHint( SDL_HINT_AUDIO_DISK_OUTPUT_FILE, "divide-no-such-folder/sound.raw" );
        SDL_SetHint( SDL_HINT_AUDIO_DRIVER, "disk" );
        REQUIRE( SDL_InitSubSystem( SDL_INIT_AUDIO ) );
        SDL_ResetHint( SDL_HINT_AUDIO_DRIVER );
        REQUIRE( SDL_AddHintCallback( SDL_HINT_AUDIO_DRIVER, onDriverHint, &fellBack ) );

        RunTeardown( nullptr, "divide-audio-silent.wav", true, TeardownMode::Playing );
        CHECK( fellBack );
    }

    TEST_CASE( "Destroying a device whose audio initialisation failed is safe", "[audio]" )
    {
        RunTeardown( "divide-no-such-audio-driver", "divide-audio-teardown-failed.wav", false, TeardownMode::Playing );
    }

    TEST_CASE( "Removing playing music clears the current playlist and evicts the audio", "[audio]" )
    {
        RunTeardown( "dummy", "divide-audio-remove-playing.wav", true, TeardownMode::RemovePlaying );
    }

    TEST_CASE( "Removing a music handle drops it from every registered playlist", "[audio]" )
    {
        platformInitRunListener::PlatformInit();
        const platformInitRunListener::LocalizationScope localization{};
        const AudioDriverScope audioDriver( "dummy" );

        Application app;
        Kernel kernel{ EngineCommandLine{}, app };
        PlatformContext& context = kernel.platformContext();
        SCOPE_EXIT
        {
            Attorney::KernelTestAccess::ReleaseUninitializedManagers( kernel );
            context.terminate();
        };
        SFXDevice& sfx = context.sfx();
        sfx.apiID( SFXDevice::AudioAPI::SDL );
        REQUIRE( sfx.initAudioAPI() == ErrorCode::NO_ERR );

        const Handle<AudioDescriptor> first{ ._generation = 0u, ._index = 1u };
        const Handle<AudioDescriptor> second{ ._generation = 0u, ._index = 2u };
        sfx.addMusic( 0u, first );
        sfx.addMusic( 0u, second );
        sfx.addMusic( 1u, first );

        sfx.removeMusic( first );
        CHECK( sfx.musicTrackCount( 0u ) == 1u );
        CHECK( sfx.musicTrackCount( 1u ) == 0u );

        // A removed handle may be freed, so a second removal and an unrelated handle must be harmless
        sfx.removeMusic( first );
        CHECK( sfx.musicTrackCount( 0u ) == 1u );
        sfx.removeMusic( second );
        CHECK( sfx.musicTrackCount( 0u ) == 0u );
    }

    TEST_CASE( "Disabled music neither starts nor becomes the current playlist", "[audio]" )
    {
        platformInitRunListener::PlatformInit();
        const platformInitRunListener::LocalizationScope localization{};
        const AudioDriverScope audioDriver( "dummy" );

        Application app;
        Kernel kernel{ EngineCommandLine{}, app };
        PlatformContext& context = kernel.platformContext();
        SCOPE_EXIT
        {
            Attorney::KernelTestAccess::ReleaseUninitializedManagers( kernel );
            context.terminate();
        };
        SFXDevice& sfx = context.sfx();
        sfx.apiID( SFXDevice::AudioAPI::SDL );
        REQUIRE( sfx.initAudioAPI() == ErrorCode::NO_ERR );

        CHECK( sfx.musicEnabled() );
        context.config().changed( false );
        sfx.setMusicEnabled( false );
        CHECK_FALSE( sfx.musicEnabled() );
        CHECK_FALSE( context.config().audio.enableMusic );
        CHECK( context.config().changed() );

        const Handle<AudioDescriptor> track{ ._generation = 0u, ._index = 1u };
        sfx.addMusic( 0u, track );
        CHECK_FALSE( sfx.playMusic( 0u ) );
        CHECK_FALSE( Attorney::MusicRemovalTestAccess::HasCurrentPlaylist( sfx ) );
        CHECK_FALSE( Attorney::MusicRemovalTestAccess::HasCachedMusic( sfx, track ) );

        sfx.playMusic( track );
        CHECK_FALSE( Attorney::MusicRemovalTestAccess::HasCachedMusic( sfx, track ) );
        CHECK_FALSE( Attorney::MusicRemovalTestAccess::IsTrackPlaying( sfx ) );

        sfx.removeMusic( track );

        // Re-enabling restarts playlist 0, which is now empty, so nothing becomes current
        sfx.setMusicEnabled( true );
        CHECK( sfx.musicEnabled() );
        CHECK_FALSE( Attorney::MusicRemovalTestAccess::HasCurrentPlaylist( sfx ) );
        context.config().changed( false );
    }

    TEST_CASE( "A finished music track advances the playlist once", "[audio]" )
    {
        MusicAdvanceState state;
        CHECK_FALSE( state.consumeAdvance() );

        state.onMusicFinished();
        CHECK( state.consumeAdvance() );
        CHECK_FALSE( state.consumeAdvance() );
    }

    TEST_CASE( "An intentional stop does not advance the playlist", "[audio]" )
    {
        MusicAdvanceState state;
        state.ignoreNextFinished();

        state.onMusicFinished();
        CHECK_FALSE( state.consumeAdvance() );

        state.onMusicFinished();
        CHECK( state.consumeAdvance() );
    }

    TEST_CASE( "Repeated ignore requests suppress only one finished track", "[audio]" )
    {
        MusicAdvanceState state;
        state.ignoreNextFinished();
        state.ignoreNextFinished();

        state.onMusicFinished();
        state.onMusicFinished();
        CHECK( state.consumeAdvance() );
    }

    TEST_CASE( "Startup music preloads and starts once after the scene is presented", "[audio][splash]" )
    {
        RunTeardown( "dummy", "startup.wav", true, TeardownMode::StartupPlayback );
    }

    TEST_CASE( "Stopping startup music before presentation cancels playback", "[audio][splash]" )
    {
        RunTeardown( "dummy", "cancelled.wav", true, TeardownMode::StartupCancelled );
    }

    TEST_CASE( "The startup handoff does not retry a failed music load", "[audio][splash]" )
    {
        RunTeardown( "dummy", "missing.wav", true, TeardownMode::StartupMissingFile );
    }
}
