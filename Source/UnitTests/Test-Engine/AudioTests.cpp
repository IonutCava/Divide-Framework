// Copyright (c) 2026 DIVIDE-Studio

#include "UnitTests/unitTestCommon.h"
#include "Platform/Audio/Headers/SFXDevice.h"

namespace Divide
{
    namespace
    {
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
}
