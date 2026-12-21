// Copyright (c) 2026 DIVIDE-Studio

#include "UnitTests/unitTestCommon.h"
#include "Platform/Input/Headers/GamepadSlots.h"
#include "Scenes/Headers/SceneInput.h"

namespace Divide
{
    using Input::GamepadSlots;
    using Input::Joystick;

    TEST_CASE( "Gamepad slots keep a pad's slot until it closes", "[input]" )
    {
        GamepadSlots slots;

        // Device IDs grow with every reconnect; slots must not follow them.
        CHECK( slots.acquire( 7u ) == Joystick::JOYSTICK_1 );
        CHECK( slots.acquire( 12u ) == Joystick::JOYSTICK_2 );
        CHECK( slots.acquire( 7u ) == Joystick::JOYSTICK_1 );
        CHECK( slots.find( 12u ) == Joystick::JOYSTICK_2 );
        CHECK( slots.device( Joystick::JOYSTICK_2 ) == 12u );

        CHECK( slots.release( 7u ) == Joystick::JOYSTICK_1 );
        CHECK( slots.find( 7u ) == Joystick::COUNT );
        CHECK( slots.device( Joystick::JOYSTICK_1 ) == GamepadSlots::NO_DEVICE );

        // A reconnected pad takes the lowest free slot; the other pad keeps its own.
        CHECK( slots.acquire( 19u ) == Joystick::JOYSTICK_1 );
        CHECK( slots.find( 12u ) == Joystick::JOYSTICK_2 );
    }

    TEST_CASE( "Gamepad slots refuse pads beyond their capacity", "[input]" )
    {
        GamepadSlots slots;

        for ( size_t i = 0u; i < GamepadSlots::CAPACITY; ++i )
        {
            CAPTURE( i );
            CHECK( slots.acquire( to_U32( 100u + i ) ) == static_cast<Joystick>(i) );
        }

        CHECK( slots.acquire( 999u ) == Joystick::COUNT );
        CHECK( slots.find( 999u ) == Joystick::COUNT );

        CHECK( slots.release( 100u ) == Joystick::JOYSTICK_1 );
        CHECK( slots.acquire( 999u ) == Joystick::JOYSTICK_1 );
    }

    TEST_CASE( "Gamepad slots ignore the null device and unknown releases", "[input]" )
    {
        GamepadSlots slots;

        CHECK( slots.acquire( GamepadSlots::NO_DEVICE ) == Joystick::COUNT );
        CHECK( slots.find( GamepadSlots::NO_DEVICE ) == Joystick::COUNT );
        CHECK( slots.release( 42u ) == Joystick::COUNT );
        CHECK( slots.device( Joystick::COUNT ) == GamepadSlots::NO_DEVICE );

        CHECK( slots.acquire( 42u ) == Joystick::JOYSTICK_1 );
    }

    TEST_CASE( "A device takes one player entry however often it reports", "[input]" )
    {
        SceneInput::PlayerIdMap players;
        players.fill( Input::InputEvent::INVALID_DEVICE_INDEX );

        CHECK( SceneInput::AssignDeviceToPlayer( players, 7u ) );
        for ( size_t event = 0u; event < players.size() + 1u; ++event )
        {
            CHECK_FALSE( SceneInput::AssignDeviceToPlayer( players, 7u ) );
        }

        CHECK( SceneInput::AssignDeviceToPlayer( players, 12u ) );
        CHECK( players[0] == 7u );
        CHECK( players[1] == 12u );

        // The first player's pad goes away. Input from the second pad must not take that place too.
        players[0] = Input::InputEvent::INVALID_DEVICE_INDEX;
        CHECK_FALSE( SceneInput::AssignDeviceToPlayer( players, 12u ) );
        CHECK( SceneInput::AssignDeviceToPlayer( players, 19u ) );
        CHECK( players[0] == 19u );
    }
}
