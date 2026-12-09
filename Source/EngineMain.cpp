
// Copyright (c) 2026 DIVIDE-Studio

#include "EngineMain.h"

#include "Platform/File/Headers/FileManagement.h"
#include "Utility/Headers/Localization.h"
#include "Core/Headers/Application.h"
#include "Core/Headers/EngineCommandLine.h"
#include "Core/Headers/RenderSmokeTest.h"

#include <cstdio>

namespace Divide {

ErrorCode Engine::Init(Application& app, const EngineCommandLine& commandLine)
{
    Profiler::RegisterApp(&app);

    // Start our application based on XML configuration.
    // If it fails to start, RunInternal shuts the profiler down and then stops the application
    const ErrorCode errorCode = app.start("config.xml", commandLine);

    if ( errorCode != ErrorCode::NO_ERR)
    {
        // If any error occurred, close the application as details should already be logged
        Console::errorfn(LOCALE_STR("APP_INIT_ERROR"), TypeUtil::ErrorCodeToString( errorCode ) );
    }

    return errorCode;
}

ErrorCode Engine::Run(const int argc, char** argv)
{
    std::vector<std::string_view> arguments;
    if ( !CollectCommandLineArguments( argc, argv, arguments ) )
    {
        std::fprintf( stderr, "Invalid command-line arguments for render smoke test.\n" );
        return ErrorCode::RENDER_SMOKE_TEST_FAILED;
    }

    const EngineCommandLine commandLine = ParseEngineCommandLine( argc, argv, arguments );
    const RenderSmokeTest::StartupCompatibility smokeCompatibility
    {
        ._disableRenderAPIDebugging = commandLine._flags._disableRenderAPIDebugging,
        ._disableEditor = commandLine._flags._disableEditor
    };
    if ( !RenderSmokeTest::Configure( arguments, smokeCompatibility ) )
    {
        return ErrorCode::RENDER_SMOKE_TEST_FAILED;
    }

    ErrorCode errorCode = PlatformInit(argc, argv);
    {
        if ( errorCode != ErrorCode::NO_ERR )
        {
            if ( !PlatformClose() )
            {
                NOP();
            }

            std::cerr << TypeUtil::ErrorCodeToString(errorCode) << std::endl;
            if ( RenderSmokeTest::Enabled() )
            {
                [[maybe_unused]] const bool recorded = RenderSmokeTest::Complete( false );
            }
            return errorCode;
        }

        Console::Start(Paths::g_logPath, OUTPUT_LOG_FILE, ERROR_LOG_FILE, !commandLine._flags._disableCopyright);
        {
            errorCode = Locale::Init();
            {
                if ( errorCode != ErrorCode::NO_ERR)
                {
                    Locale::Clear();
                    Console::errorfn("Error detected during engine startup: [ {} ]", TypeUtil::ErrorCodeToString(errorCode));
                }
                else
                {
                    errorCode = RunInternal(commandLine);
                    if (errorCode != ErrorCode::NO_ERR)
                    {
                        Console::errorfn(LOCALE_STR("ENGINE_INIT_ERROR"), TypeUtil::ErrorCodeToString(errorCode));
                    }
                }
            }
            Locale::Clear();
        }
        Console::Stop();
    }

    if (!PlatformClose())
    {
        errorCode = ErrorCode::PLATFORM_CLOSE_ERROR;
        std::cerr << TypeUtil::ErrorCodeToString(errorCode) << std::endl;
    }

    if ( RenderSmokeTest::Enabled() && !RenderSmokeTest::Complete( errorCode == ErrorCode::NO_ERR ) && errorCode == ErrorCode::NO_ERR )
    {
        errorCode = ErrorCode::RENDER_SMOKE_TEST_FAILED;
    }

    return errorCode;
}


ErrorCode Engine::RunInternal(const EngineCommandLine& commandLine)
{  
    //Win32: SetProcessDpiAwareness
    EnforceDPIScaling();

    Profiler::Initialise();

    AppStepResult result = AppStepResult::COUNT;

    U64 restartCount = 0u;

    ErrorCode errorCode = ErrorCode::NO_ERR;

    do
    {
        U64 stepCount = 0u;

        const auto startTime = std::chrono::high_resolution_clock::now();

        // Start the engine
        Application app;
        errorCode = Init( app, commandLine );
        if (errorCode == ErrorCode::NO_ERR)
        {
            // Step the entire application
            while ( (result = app.step()) == AppStepResult::OK )
            {
                ++stepCount;
            }
        }
        else
        {
            result = AppStepResult::ERROR;
        }

        if ( RenderSmokeTest::Enabled() )
        {
            RenderSmokeTest::RecordAppStop( result == AppStepResult::STOP );
            if ( result != AppStepResult::STOP && errorCode == ErrorCode::NO_ERR )
            {
                errorCode = ErrorCode::RENDER_SMOKE_TEST_FAILED;
            }
        }

        Profiler::Shutdown();
        app.stop(result);

        Console::printfn( LOCALE_STR("SHUTDOWN_REQUEST"),
                            TypeUtil::AppStepResultToString( result ),
                            stepCount,
                            restartCount,
                            std::chrono::duration_cast<std::chrono::seconds>(std::chrono::high_resolution_clock::now() - startTime).count());

        ++restartCount;

    } while (errorCode == ErrorCode::NO_ERR && (result == AppStepResult::RESTART || result == AppStepResult::RESTART_CLEAR_CACHE));

    return errorCode;
}

}
