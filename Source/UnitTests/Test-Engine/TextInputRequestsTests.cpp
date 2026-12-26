// Copyright (c) 2026 DIVIDE-Studio

#include "UnitTests/unitTestCommon.h"
#include "Core/Headers/TextInputRequests.h"
#include "Platform/Input/Headers/AutoKeyRepeat.h"

namespace Divide
{
    namespace
    {
        constexpr U32 MAIN_WINDOW  = 1u;
        constexpr U32 OTHER_WINDOW = 2u;

        /// Stands in for SDL: remembers which windows have text input on
        struct FakeTextInput
        {
            [[nodiscard]] bool operator()( const U32 windowID, const bool state, const bool logFailure )
            {
                ++_calls;
                if ( _refuses )
                {
                    _loggedFailures += logFailure ? 1u : 0u;
                    return false;
                }

                _isOn[windowID] = state;
                return true;
            }

            std::array<bool, 3u> _isOn{};
            U32  _calls          = 0u;
            U32  _loggedFailures = 0u;
            bool _refuses        = false;
        };
    }

    TEST_CASE( "Text input stays on until the last consumer of a window lets go", "[kernel][input][text-input]" )
    {
        const auto [first, second] = GENERATE( std::pair{ InputConsumerType::Editor, InputConsumerType::GUI },
                                               std::pair{ InputConsumerType::GUI, InputConsumerType::Editor } );
        FakeTextInput sdl;
        TextInputRequests requests;

        requests.update( first, MAIN_WINDOW, sdl );
        requests.update( second, MAIN_WINDOW, sdl );
        CHECK( sdl._isOn[MAIN_WINDOW] );

        requests.update( first, 0u, sdl );
        CHECK( sdl._isOn[MAIN_WINDOW] );

        requests.update( second, 0u, sdl );
        CHECK_FALSE( sdl._isOn[MAIN_WINDOW] );

        // Consumers repeat their request every frame
        const U32 calls = sdl._calls;
        requests.update( first, 0u, sdl );
        requests.update( second, 0u, sdl );
        CHECK( sdl._calls == calls );
    }

    TEST_CASE( "Text input follows a consumer to another window", "[kernel][input][text-input]" )
    {
        FakeTextInput sdl;
        TextInputRequests requests;

        requests.update( InputConsumerType::GUI, MAIN_WINDOW, sdl );
        requests.update( InputConsumerType::GUI, OTHER_WINDOW, sdl );
        CHECK_FALSE( sdl._isOn[MAIN_WINDOW] );
        CHECK( sdl._isOn[OTHER_WINDOW] );
    }

    TEST_CASE( "A refused text input change is retried and logged once", "[kernel][input][text-input]" )
    {
        FakeTextInput sdl;
        TextInputRequests requests;

        sdl._refuses = true;
        requests.update( InputConsumerType::GUI, MAIN_WINDOW, sdl );
        requests.update( InputConsumerType::GUI, MAIN_WINDOW, sdl );
        CHECK( sdl._calls == 2u );
        CHECK( sdl._loggedFailures == 1u );

        sdl._refuses = false;
        requests.update( InputConsumerType::GUI, MAIN_WINDOW, sdl );
        CHECK( sdl._isOn[MAIN_WINDOW] );

        sdl._refuses = true;
        requests.update( InputConsumerType::GUI, 0u, sdl );
        requests.update( InputConsumerType::GUI, 0u, sdl );
        CHECK( sdl._isOn[MAIN_WINDOW] );
        CHECK( sdl._loggedFailures == 2u );

        sdl._refuses = false;
        requests.update( InputConsumerType::GUI, 0u, sdl );
        CHECK_FALSE( sdl._isOn[MAIN_WINDOW] );
    }

    namespace
    {
        struct CountingRepeat final : Input::AutoRepeatKey
        {
            void repeatKey( const Input::KeyEvent& evt ) override { _repeated.push_back( evt._key ); }

            vector<Input::KeyCode> _repeated;
        };
    }

    TEST_CASE( "A held key repeats until it is released itself", "[input][text-input]" )
    {
        constexpr U64 PAST_INITIAL_DELAY_US = 350'000u;
        Input::KeyEvent shift{ nullptr, 0u };
        shift._key = Input::KeyCode::KC_LSHIFT;
        Input::KeyEvent backspace{ nullptr, 0u };
        backspace._key = Input::KeyCode::KC_BACK;

        CountingRepeat repeat;
        repeat.begin( shift );
        repeat.begin( backspace );
        repeat.end( shift );
        repeat.update( PAST_INITIAL_DELAY_US );
        REQUIRE_FALSE( repeat._repeated.empty() );
        CHECK( repeat._repeated.back() == Input::KeyCode::KC_BACK );

        repeat._repeated.clear();
        repeat.end( backspace );
        repeat.update( PAST_INITIAL_DELAY_US );
        CHECK( repeat._repeated.empty() );
    }
} // namespace Divide
