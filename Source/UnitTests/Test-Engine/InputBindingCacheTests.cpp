// Copyright (c) 2026 DIVIDE-Studio

#include "UnitTests/unitTestCommon.h"

#include "Core/Headers/StringHelper.h"
#include "Platform/File/Headers/ResourcePath.h"
#include "Scenes/Headers/SceneInput.h"
#include "Utility/Headers/XMLNode.h"

namespace Divide
{
    namespace
    {
        struct FlushingCallback
        {
            InputBindingCache* _cache{ nullptr };
            U32* _calls{ nullptr };

            FlushingCallback( InputBindingCache* cache, U32* calls ) noexcept
                : _cache( cache )
                , _calls( calls )
            {
            }

            FlushingCallback( const FlushingCallback& other )
                : _cache( other._cache )
                , _calls( other._calls )
            {
                _cache->flush();
            }

            FlushingCallback& operator=( const FlushingCallback& other ) = default;

            void operator()( InputParams ) const noexcept
            {
                ++*_calls;
            }
        };

        PressReleaseActions PressActions( const std::initializer_list<U16> ids )
        {
            PressReleaseActions::Entry entry;
            for ( const U16 id : ids )
            {
                entry.pressIDs().insert( id );
            }

            PressReleaseActions actions;
            const bool added = actions.add( entry );
            DIVIDE_UNUSED( added );
            return actions;
        }

        void Press( const PressReleaseActionCbks& cbks )
        {
            const InputParams params{ Input::InputDeviceType::KEYBOARD, 0u, 0u };
            for ( const auto& action : cbks._entries.front()._actions[to_base( PressReleaseActions::Action::PRESS )] )
            {
                action( params );
            }
        }

        void LoadKeyBindings( XML::Document& bindingsOut )
        {
            string error;
            const ResourcePath path = ResourcePath{ "Config" } / "KeyBindings.xml";
            const bool isLoaded = bindingsOut.load( path, XML::Whitespace::TRIM, &error );
            INFO( error.c_str() );
            REQUIRE( isLoaded );
        }

        vector<std::string> ActionIDs( const XML::Node binding, const std::string_view attribute )
        {
            const std::string actions{ binding.attribute( attribute ).value_or( "" ) };
            return Util::Split<vector<std::string>, std::string>( actions.c_str(), ',' );
        }
    }

    TEST_CASE( "A binding cache flushed during a dispatch keeps the running entry and resolves later lookups again", "[input]" )
    {
        InputActionList actionList;
        U32 oldCalls = 0u;
        U32 newCalls = 0u;
        REQUIRE( actionList.registerInputAction( 1u, [&oldCalls]( InputParams ) { ++oldCalls; } ) );
        REQUIRE( actionList.registerInputAction( 2u, [&newCalls]( InputParams ) { ++newCalls; } ) );

        InputBindingCache cache;
        const PressReleaseActionCbks* running = cache.resolveKey( Input::KeyCode::KC_A, PressActions( { 1u } ), actionList );
        REQUIRE( running != nullptr );

        cache.beginDispatch();
        cache.flush();
        CHECK( cache.findKey( Input::KeyCode::KC_A ) == nullptr );
        CHECK( cache.retiredCount() == 1u );

        cache.flush();
        CHECK( cache.retiredCount() == 2u );

        Press( *running );
        CHECK( oldCalls == 1u );

        const PressReleaseActionCbks* rebound = cache.resolveKey( Input::KeyCode::KC_A, PressActions( { 2u } ), actionList );
        REQUIRE( rebound != nullptr );
        Press( *rebound );
        CHECK( newCalls == 1u );
        CHECK( oldCalls == 1u );

        cache.endDispatch();
        CHECK( cache.retiredCount() == 0u );
        CHECK( cache.findKey( Input::KeyCode::KC_A ) == rebound );

        cache.flush();
        CHECK( cache.retiredCount() == 0u );
        CHECK( cache.findKey( Input::KeyCode::KC_A ) == nullptr );
    }

    TEST_CASE( "A callback copy that flushes the binding cache cannot leave a partial entry", "[input]" )
    {
        InputBindingCache cache;
        InputActionList actionList;
        U32 calls = 0u;
        REQUIRE( actionList.registerInputAction( 1u, FlushingCallback{ &cache, &calls } ) );
        REQUIRE( actionList.registerInputAction( 2u, FlushingCallback{ &cache, &calls } ) );
        const PressReleaseActions actions = PressActions( { 1u, 2u } );

        SECTION( "Outside a dispatch" )
        {
            const PressReleaseActionCbks* cbks = cache.resolveKey( Input::KeyCode::KC_A, actions, actionList );
            REQUIRE( cbks != nullptr );
            CHECK( cache.findKey( Input::KeyCode::KC_A ) == cbks );
            Press( *cbks );
            CHECK( calls == 2u );
        }

        SECTION( "Inside a dispatch" )
        {
            cache.beginDispatch();
            const PressReleaseActionCbks* cbks = cache.resolveMouse( Input::MouseButton::MB_Left, actions, actionList );
            REQUIRE( cbks != nullptr );
            CHECK( cache.findMouse( Input::MouseButton::MB_Left ) == cbks );
            Press( *cbks );
            CHECK( calls == 2u );
            cache.endDispatch();
            CHECK( cache.retiredCount() == 0u );
        }
    }

    TEST_CASE( "Binding cache dispatch depth does not wrap past 255 nested dispatches", "[input]" )
    {
        InputActionList actionList;
        REQUIRE( actionList.registerInputAction( 1u, []( InputParams ) {} ) );

        InputBindingCache cache;
        const JoystickMapKey key{ ._id = 3u, ._element = Input::JoystickElementType::BUTTON_PRESS };
        const PressReleaseActionCbks* cbks = cache.resolveJoystick( Input::Joystick::JOYSTICK_1, key, PressActions( { 1u } ), actionList );
        REQUIRE( cbks != nullptr );
        CHECK( cache.findJoystick( Input::Joystick::JOYSTICK_1, key ) == cbks );

        constexpr U32 depth = 300u;
        for ( U32 i = 0u; i < depth; ++i )
        {
            cache.beginDispatch();
        }

        cache.flush();
        for ( U32 i = 1u; i < depth; ++i )
        {
            cache.endDispatch();
            REQUIRE( cache.retiredCount() == 1u );
        }

        CHECK( cbks->_entries.size() == 1u );
        cache.endDispatch();
        CHECK( cache.retiredCount() == 0u );
        CHECK( cache.findJoystick( Input::Joystick::JOYSTICK_1, key ) == nullptr );
    }

    TEST_CASE( "A mouse button released with a modifier also runs its plain release actions", "[input][xml]" )
    {
        XML::Document bindings;
        LoadKeyBindings( bindings );

        const XML::Node mouseButtons = bindings.root().child( "mouseButtons" );
        size_t comparedBindings = 0u;
        for ( const XML::Node plain : mouseButtons.children() )
        {
            if ( plain.attribute( "modifier" ).has_value() )
            {
                continue;
            }

            for ( const XML::Node modified : mouseButtons.children() )
            {
                if ( !modified.attribute( "modifier" ).has_value() || modified.text() != plain.text() )
                {
                    continue;
                }

                ++comparedBindings;
                const auto modifiedActions = ActionIDs( modified, "actionUp" );
                for ( const std::string& action : ActionIDs( plain, "actionUp" ) )
                {
                    CAPTURE( std::string{ plain.text() }, action );
                    CHECK( std::ranges::find( modifiedActions, action ) != modifiedActions.end() );
                }
            }
        }
        CHECK( comparedBindings > 0u );
    }

    TEST_CASE( "Key bindings use known attributes and only the mouse starts a drag selection", "[input][xml]" )
    {
        XML::Document bindings;
        LoadKeyBindings( bindings );
        const XML::Node root = bindings.root();

        std::string dragSelectBegin;
        for ( const XML::Node action : root.child( "actions" ).children() )
        {
            if ( action.attribute( "name" ).value_or( "" ) == "drag select begin" )
            {
                dragSelectBegin = action.attribute( "id" ).value_or( "" );
            }
        }
        REQUIRE_FALSE( dragSelectBegin.empty() );

        const XML::Node mouseButtons = root.child( "mouseButtons" );
        vector<XML::Node> devices{ root.child( "keys" ), mouseButtons };
        for ( const XML::Node joystick : root.child( "joystickButtons" ).children() )
        {
            devices.push_back( joystick );
        }
        REQUIRE( devices.size() > 2u );

        constexpr std::array<std::string_view, 3u> ATTRIBUTES{ "actionDown", "actionUp", "modifier" };
        for ( const XML::Node& device : devices )
        {
            REQUIRE( device.valid() );
            for ( const XML::Node binding : device.children() )
            {
                CAPTURE( std::string{ device.name() }, std::string{ binding.text() } );
                CHECK( binding.unknownAttributes( ATTRIBUTES ).empty() );
                if ( device == mouseButtons )
                {
                    continue;
                }

                // Other devices have no cursor position to start from
                for ( const std::string_view attribute : { ATTRIBUTES[0], ATTRIBUTES[1] } )
                {
                    const vector<std::string> actions = ActionIDs( binding, attribute );
                    CHECK( std::ranges::find( actions, dragSelectBegin ) == actions.end() );
                }
            }
        }
    }
}
