// Copyright (c) 2026 DIVIDE-Studio

#include "UnitTests/unitTestCommon.h"
#include "Platform/Input/Headers/DeviceBindings.h"

namespace Divide
{
    using Input::DeviceBindings;
    using Input::InputDeviceType;

    TEST_CASE( "Device bindings let every device drive the only local player", "[input]" )
    {
        const DeviceBindings bindings;

        for ( const U8 playerCount : { U8{ 0u }, U8{ 1u } } )
        {
            CAPTURE( playerCount );
            CHECK( bindings.playerForDevice( InputDeviceType::GAMEPAD, 7u, playerCount ) == 0u );
            CHECK( bindings.playerForDevice( InputDeviceType::KEYBOARD, 0u, playerCount ) == 0u );
            CHECK( bindings.playerForDevice( InputDeviceType::MOUSE, 3u, playerCount ) == 0u );
        }
    }

    TEST_CASE( "Device bindings drop devices with no player once a second player joins", "[input]" )
    {
        DeviceBindings bindings;
        REQUIRE( bindings.bind( InputDeviceType::KEYBOARD, 0u, 0u ) );
        REQUIRE( bindings.bind( InputDeviceType::GAMEPAD, 7u, 1u ) );

        CHECK( bindings.playerForDevice( InputDeviceType::GAMEPAD, 7u, 2u ) == 1u );
        CHECK( bindings.playerForDevice( InputDeviceType::GAMEPAD, 9u, 2u ) == DeviceBindings::NO_PLAYER );
        CHECK( bindings.playerForDevice( InputDeviceType::MOUSE, 1u, 2u ) == DeviceBindings::NO_PLAYER );

        // Every keyboard is one device, whatever ID its events carry.
        CHECK( bindings.playerForDevice( InputDeviceType::KEYBOARD, 42u, 2u ) == 0u );

        // A pad and a joystick with the same ID are different devices.
        CHECK( bindings.playerForDevice( InputDeviceType::JOYSTICK, 7u, 2u ) == DeviceBindings::NO_PLAYER );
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

        SECTION( "Removing a player releases all of its devices" )
        {
            REQUIRE( bindings.bind( InputDeviceType::GAMEPAD, 11u, 2u ) );
            bindings.unbindPlayer( 1u );
            CHECK( bindings.boundPlayer( InputDeviceType::GAMEPAD, 7u ) == DeviceBindings::NO_PLAYER );
            CHECK( bindings.boundPlayer( InputDeviceType::GAMEPAD, 9u ) == DeviceBindings::NO_PLAYER );
            CHECK( bindings.boundPlayer( InputDeviceType::GAMEPAD, 11u ) == 2u );
        }

        SECTION( "Removing a device releases only that device" )
        {
            bindings.unbindDevice( InputDeviceType::GAMEPAD, 7u );
            CHECK( bindings.boundPlayer( InputDeviceType::GAMEPAD, 7u ) == DeviceBindings::NO_PLAYER );
            CHECK( bindings.boundPlayer( InputDeviceType::GAMEPAD, 9u ) == 1u );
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
}
