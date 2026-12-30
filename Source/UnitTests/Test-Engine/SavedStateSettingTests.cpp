// Copyright (c) 2026 DIVIDE-Studio

#include "UnitTests/unitTestCommon.h"

#include "Managers/Headers/ProjectManager.h"
#include "Scenes/Headers/SceneState.h"
#include "UnitTests/Test-Engine/XMLTestHelpers.h"

namespace Divide
{
    namespace
    {
        /// Autosaves in one minute of play at 60 frames per second
        [[nodiscard]] U32 CountAutoSaves( const bool savesState )
        {
            U64 timerUS = 0u;
            U32 count   = 0u;
            for ( U32 frame = 0u; frame < 60u * 60u; ++frame )
            {
                count += LoadSave::AutoSaveDue( timerUS, 16'667u, savesState ) ? 1u : 0u;
            }
            return count;
        }
    }

    TEST_CASE( "A scene saves its state unless its file says otherwise", "[scene][scene_save]" )
    {
        platformInitRunListener::PlatformInit();

        XML::Document tree;
        CHECK( LoadSavedStateEnabled( tree.root() ) );

        UnitTests::PutXML( tree.root(), "savedState@enabled", "false" );
        CHECK_FALSE( LoadSavedStateEnabled( tree.root() ) );

        for ( const bool enabled : { true, false } )
        {
            XML::Document saved;
            SaveSavedStateEnabled( saved.root(), enabled );
            CHECK( LoadSavedStateEnabled( saved.root() ) == enabled );
        }
    }

    TEST_CASE( "Autosaves are due at intervals and only for a scene that saves its state", "[scene_save]" )
    {
        const U32 count = CountAutoSaves( true );
        CHECK( count >= 5u );
        CHECK( count <= 12u );
        CHECK( CountAutoSaves( false ) == 0u );
    }

    TEST_CASE( "Time in a scene that does not save its state does not count towards the next autosave", "[scene_save]" )
    {
        U64 timerUS = 0u;
        CHECK_FALSE( LoadSave::AutoSaveDue( timerUS, Time::SecondsToMicroseconds<U64>( 60 ), false ) );
        CHECK_FALSE( LoadSave::AutoSaveDue( timerUS, 1u, true ) );
    }
}
