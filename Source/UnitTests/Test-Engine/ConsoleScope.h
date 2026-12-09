// Copyright (c) 2026 DIVIDE-Studio

#pragma once
#ifndef DVD_TEST_CONSOLE_SCOPE_H_
#define DVD_TEST_CONSOLE_SCOPE_H_

#include "Core/Headers/Console.h"

namespace Divide
{
    /// Starts the console for one test and restores its flags and the standard streams afterwards.
    struct ConsoleScope
    {
        ConsoleScope()
            : _out( std::cout.rdbuf() )
            , _err( std::cerr.rdbuf() )
        {
            for ( size_t i = 0u; i < _flags.size(); ++i )
            {
                _previousFlags[i] = Console::IsFlagSet( _flags[i] );
            }
#if defined(IS_WINDOWS_BUILD)
            constexpr std::string_view nullDevice = "NUL";
#else
            constexpr std::string_view nullDevice = "/dev/null";
#endif
            Console::Start( ResourcePath{}, nullDevice, nullDevice, false );
            std::cout.rdbuf( _out );
            std::cerr.rdbuf( _err );
            Console::ToggleFlag( Console::Flags::PRINT_IMMEDIATE, true );
            Console::ToggleFlag( Console::Flags::PRINT_TO_STD_CONSOLE, false );
        }

        ~ConsoleScope()
        {
            Console::Flush();
            Console::Stop();
            std::cout.rdbuf( _out );
            std::cerr.rdbuf( _err );
            for ( size_t i = 0u; i < _flags.size(); ++i )
            {
                Console::ToggleFlag( _flags[i], _previousFlags[i] );
            }
        }

        static constexpr std::array<Console::Flags, 9u> _flags{{
            Console::Flags::DECORATE_TIMESTAMP, Console::Flags::DECORATE_THREAD_ID,
            Console::Flags::DECORATE_SEVERITY, Console::Flags::DECORATE_FRAME,
            Console::Flags::ENABLE_OUTPUT, Console::Flags::ENABLE_ERROR_STREAM,
            Console::Flags::PRINT_IMMEDIATE, Console::Flags::FLUSH_ON_PRINT,
            Console::Flags::PRINT_TO_STD_CONSOLE
        }};
        std::array<bool, _flags.size()> _previousFlags{};
        std::streambuf* _out;
        std::streambuf* _err;
    };
}

#endif //DVD_TEST_CONSOLE_SCOPE_H_
