// Copyright (c) 2026 DIVIDE-Studio

#include "UnitTests/unitTestCommon.h"
#include "Platform/Input/Headers/DeviceBindings.h"
#include "Scenes/Headers/SceneInput.h"

namespace Divide
{
    using Input::DeviceBindings;
    using Input::InputDeviceType;

    TEST_CASE( "Device bindings let every device drive the only local player", "[input]" )
    {
        DeviceBindings bindings;

        SECTION( "With no player, input goes to player 0" )
        {
            CHECK( bindings.playerForDevice( InputDeviceType::GAMEPAD, 7u ) == 0u );
        }

        SECTION( "A lone player gets every device, whatever its index" )
        {
            bindings.addPlayer( 0u );
            bindings.addPlayer( 1u );
            REQUIRE( bindings.bind( InputDeviceType::GAMEPAD, 7u, 0u ) );
            bindings.removePlayer( 0u );

            CHECK( bindings.playerForDevice( InputDeviceType::GAMEPAD, 7u ) == 1u );
            CHECK( bindings.playerForDevice( InputDeviceType::GAMEPAD, 9u ) == 1u );
            CHECK( bindings.playerForDevice( InputDeviceType::MOUSE, 3u ) == 1u );
        }
    }

    TEST_CASE( "Device bindings drop devices with no player once a second player joins", "[input]" )
    {
        DeviceBindings bindings;
        bindings.addPlayer( 0u );
        bindings.addPlayer( 1u );
        REQUIRE( bindings.bind( InputDeviceType::GAMEPAD, 7u, 1u ) );

        CHECK( bindings.playerForDevice( InputDeviceType::GAMEPAD, 7u ) == 1u );
        CHECK( bindings.playerForDevice( InputDeviceType::GAMEPAD, 9u ) == DeviceBindings::NO_PLAYER );

        // Keyboard and mouse stay with the first player, whatever ID their events carry.
        CHECK( bindings.playerForDevice( InputDeviceType::KEYBOARD, 42u ) == 0u );
        CHECK( bindings.playerForDevice( InputDeviceType::MOUSE, 3u ) == 0u );

        // A pad and a joystick with the same ID are different devices.
        CHECK( bindings.playerForDevice( InputDeviceType::JOYSTICK, 7u ) == DeviceBindings::NO_PLAYER );

        // A binding to a player who has not joined drives nobody.
        REQUIRE( bindings.bind( InputDeviceType::GAMEPAD, 9u, 3u ) );
        CHECK( bindings.playerForDevice( InputDeviceType::GAMEPAD, 9u ) == DeviceBindings::NO_PLAYER );
    }

    TEST_CASE( "Device bindings follow players as they leave", "[input]" )
    {
        DeviceBindings bindings;
        bindings.addPlayer( 0u );
        bindings.addPlayer( 1u );
        bindings.addPlayer( 2u );
        REQUIRE( bindings.bind( InputDeviceType::GAMEPAD, 7u, 1u ) );
        REQUIRE( bindings.bind( InputDeviceType::GAMEPAD, 9u, 2u ) );

        SECTION( "Keyboard and mouse pass to the lowest remaining player" )
        {
            REQUIRE( bindings.bind( InputDeviceType::KEYBOARD, 0u, 1u ) );
            bindings.removePlayer( 1u );
            CHECK( bindings.playerForDevice( InputDeviceType::KEYBOARD, 0u ) == 0u );

            bindings.removePlayer( 0u );
            bindings.addPlayer( 0u );
            CHECK( bindings.playerForDevice( InputDeviceType::KEYBOARD, 0u ) == 2u );
            CHECK( bindings.playerForDevice( InputDeviceType::MOUSE, 0u ) == 2u );
        }

        SECTION( "A keyboard the game took away stays free when another player joins" )
        {
            bindings.unbindDevice( InputDeviceType::KEYBOARD, 0u );
            bindings.addPlayer( 3u );
            CHECK( bindings.playerForDevice( InputDeviceType::KEYBOARD, 0u ) == DeviceBindings::NO_PLAYER );
            CHECK( bindings.playerForDevice( InputDeviceType::MOUSE, 0u ) == 0u );
        }

        SECTION( "A leaving player's pads drive nobody, even after a new player takes its index" )
        {
            bindings.removePlayer( 1u );
            bindings.addPlayer( 1u );
            CHECK( bindings.playerForDevice( InputDeviceType::GAMEPAD, 7u ) == DeviceBindings::NO_PLAYER );
            CHECK( bindings.playerForDevice( InputDeviceType::GAMEPAD, 9u ) == 2u );
        }

        SECTION( "With every player gone, keyboard and mouse go to the next player to join" )
        {
            bindings.removePlayer( 0u );
            bindings.removePlayer( 1u );
            bindings.removePlayer( 2u );
            bindings.addPlayer( 3u );
            bindings.addPlayer( 1u );
            CHECK( bindings.playerForDevice( InputDeviceType::KEYBOARD, 0u ) == 3u );
        }
    }

    TEST_CASE( "Device bindings move, release and refuse bindings", "[input]" )
    {
        DeviceBindings bindings;
        REQUIRE( bindings.bind( InputDeviceType::GAMEPAD, 7u, 1u ) );
        REQUIRE( bindings.bind( InputDeviceType::GAMEPAD, 9u, 1u ) );

        SECTION( "Rebinding moves the device to the new player" )
        {
            REQUIRE( bindings.bind( InputDeviceType::GAMEPAD, 7u, 2u ) );
            CHECK( bindings.boundPlayer( InputDeviceType::GAMEPAD, 7u ) == 2u );
            CHECK( bindings.boundPlayer( InputDeviceType::GAMEPAD, 9u ) == 1u );
        }

        SECTION( "Removing a device releases only that device" )
        {
            bindings.unbindDevice( InputDeviceType::GAMEPAD, 7u );
            CHECK( bindings.boundPlayer( InputDeviceType::GAMEPAD, 7u ) == DeviceBindings::NO_PLAYER );
            CHECK( bindings.boundPlayer( InputDeviceType::GAMEPAD, 9u ) == 1u );
        }

        SECTION( "Gamepads that closed unseen lose their binding, and nothing else does" )
        {
            REQUIRE( bindings.bind( InputDeviceType::KEYBOARD, 0u, 2u ) );
            Input::GamepadSlots open;
            CHECK( open.acquire( 9u ) == Input::Joystick::JOYSTICK_1 );

            bindings.unbindClosedGamepads( open );
            CHECK( bindings.boundPlayer( InputDeviceType::GAMEPAD, 7u ) == DeviceBindings::NO_PLAYER );
            CHECK( bindings.boundPlayer( InputDeviceType::GAMEPAD, 9u ) == 1u );
            CHECK( bindings.boundPlayer( InputDeviceType::KEYBOARD, 0u ) == 2u );
        }

        SECTION( "Players beyond the local limit cannot take devices" )
        {
            CHECK_FALSE( bindings.bind( InputDeviceType::GAMEPAD, 13u, Config::MAX_LOCAL_PLAYER_COUNT ) );
            CHECK( bindings.boundPlayer( InputDeviceType::GAMEPAD, 13u ) == DeviceBindings::NO_PLAYER );
        }

        SECTION( "A full table refuses new devices but still moves bound ones" )
        {
            U32 device = 100u;
            while ( bindings.bind( InputDeviceType::GAMEPAD, device, 0u ) )
            {
                ++device;
            }

            CHECK( device - 100u + 2u == DeviceBindings::CAPACITY );
            CHECK( bindings.boundPlayer( InputDeviceType::GAMEPAD, device ) == DeviceBindings::NO_PLAYER );
            CHECK( bindings.bind( InputDeviceType::GAMEPAD, 7u, 3u ) );
            CHECK( bindings.boundPlayer( InputDeviceType::GAMEPAD, 7u ) == 3u );
        }
    }

    TEST_CASE( "An input event stops once one of its actions gives the device to another player", "[input]" )
    {
        DeviceBindings bindings;
        bindings.addPlayer( 0u );
        bindings.addPlayer( 1u );
        REQUIRE( bindings.bind( InputDeviceType::GAMEPAD, 7u, 1u ) );

        bool unbinds = false;
        U32 moves = 0u;
        PressReleaseActionCbks binding{};
        auto& actions = binding._entries.emplace_back()._actions[to_base( PressReleaseActions::Action::PRESS )];
        actions.push_back( [&bindings, &unbinds]( InputParams )
        {
            if ( unbinds )
            {
                bindings.unbindDevice( InputDeviceType::GAMEPAD, 7u );
            }
        } );
        actions.push_back( [&moves]( InputParams ) { ++moves; } );

        const InputParams params{ InputDeviceType::GAMEPAD, 7u, 0 };
        CHECK( binding.run( params, 0u, true, &bindings ) );
        CHECK( moves == 1u );

        unbinds = true;
        CHECK( binding.run( params, 0u, true, &bindings ) );
        CHECK( moves == 1u );
    }

    TEST_CASE( "An input event stops once one of its actions removes the last player", "[input]" )
    {
        const PressReleaseActions::Action action = GENERATE( PressReleaseActions::Action::PRESS,
                                                             PressReleaseActions::Action::RELEASE );

        DeviceBindings bindings;
        bindings.addPlayer( 0u );

        U32 laterActions = 0u;
        PressReleaseActionCbks binding{};
        auto& actions = binding._entries.emplace_back()._actions[to_base( action )];
        actions.push_back( [&bindings]( InputParams ) { bindings.removePlayer( 0u ); } );
        actions.push_back( [&laterActions]( InputParams ) { ++laterActions; } );

        const InputParams params{ InputDeviceType::KEYBOARD, 0u, 0 };
        const bool onPress = action == PressReleaseActions::Action::PRESS;
        CHECK( binding.run( params, 0u, onPress, &bindings ) );
        CHECK( laterActions == 0u );

        // Without any player, as in a scene that has none yet, every action runs
        CHECK( binding.run( params, 0u, onPress, &bindings ) );
        CHECK( laterActions == 1u );
    }
}
