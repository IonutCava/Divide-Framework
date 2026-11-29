// Copyright (c) 2026 DIVIDE-Studio

#include "UnitTests/unitTestCommon.h"
#include "Platform/Audio/Headers/SFXDevice.h"

namespace Divide
{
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
