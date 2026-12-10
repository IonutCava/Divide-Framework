// Copyright (c) 2026 DIVIDE-Studio

#include "Headers/EngineCommandLine.h"

#include "Headers/StringHelper.h"

#include <utility>

namespace Divide
{
    bool CollectCommandLineArguments( const I32 argc, char** argv, std::vector<std::string_view>& argumentsOut )
    {
        if ( argc < 0 || ( argc > 0 && argv == nullptr ) )
        {
            return false;
        }

        std::vector<std::string_view> arguments;
        arguments.reserve( argc > 1 ? to_size( argc - 1 ) : 0u );
        for ( I32 i = 1; i < argc; ++i )
        {
            if ( argv[i] != nullptr )
            {
                arguments.emplace_back( argv[i] );
            }
        }

        argumentsOut = std::move( arguments );
        return true;
    }

    EngineCommandLine ParseEngineCommandLine( const I32 argc, char** argv,
                                             const std::span<const std::string_view> arguments )
    {
        EngineCommandLine result;
        result._argc = argc;
        result._argv = argv;

        const auto isFlag = []( const std::string_view argument, const std::string_view name )
        {
            return Util::MatchCommandLineArgument( argument, name )._kind == Util::CommandLineArgumentKind::FLAG;
        };
        for ( const std::string_view argument : arguments )
        {
            result._flags._disableCopyright |= isFlag( argument, "disableCopyright" );
            result._flags._disableRenderAPIDebugging |= isFlag( argument, "disableRenderAPIDebugging" );
            result._flags._disableAssertOnRenderAPIError |= isFlag( argument, "disableAssertOnRenderAPIError" );
            result._flags._disableSPIRVForOpenGL |= isFlag( argument, "disableSPIRVForOpenGL" );
            result._flags._enableSPIRVForOpenGL |= isFlag( argument, "enableSPIRVForOpenGL" );
            result._flags._disableEditor |= isFlag( argument, "disableEditor" );
        }

        result._startupValid = StartupLaunch::ParseOptions( arguments, result._startup, result._startupParseError );
        return result;
    }
}
