

#include "Core/Headers/Application.h"

namespace Divide::Profiler
{
#if USE_OPTICK

    namespace
    {
        Divide::Application* g_appPtr = nullptr;
        std::atomic_bool g_optickCaptureActive{ false };
        std::atomic<U64> g_optickCaptureGeneration{ 0u };
    }

    bool OnProfilerStateChanged( const Profiler::State state )
    {
        if ( g_appPtr != nullptr ) [[likely]]
        {
            return Attorney::ApplicationProfiler::onProfilerStateChanged( g_appPtr, state);
        }

        return true;
    }

    static constexpr bool g_TrackOptickStateChange = false;
    static bool OnOptickStateChanged( const Optick::State::Type state )
    {
        switch(state)
        {
            case Optick::State::START_CAPTURE:
                g_optickCaptureActive.store( true, std::memory_order_release );
                g_optickCaptureGeneration.fetch_add( 1u, std::memory_order_acq_rel );
                return g_TrackOptickStateChange ? OnProfilerStateChanged( Profiler::State::STARTED ) : true;
            case Optick::State::STOP_CAPTURE:
            case Optick::State::CANCEL_CAPTURE:
                g_optickCaptureActive.store( false, std::memory_order_release );
                g_optickCaptureGeneration.fetch_add( 1u, std::memory_order_acq_rel );
                return g_TrackOptickStateChange ? OnProfilerStateChanged( Profiler::State::STOPPED ) : true;

            default:
            case Optick::State::DUMP_CAPTURE: break;
        }

        return g_TrackOptickStateChange ? OnProfilerStateChanged( Profiler::State::COUNT ) : true;
    }
#endif //USE_OPTICK

    bool IsCaptureActive() noexcept
    {
#if USE_OPTICK
        return g_optickCaptureActive.load( std::memory_order_acquire );
#else
        return false;
#endif
    }

    U64 CaptureGeneration() noexcept
    {
#if USE_OPTICK
        return g_optickCaptureGeneration.load( std::memory_order_acquire );
#else
        return 0u;
#endif
    }

    void RegisterApp( Application * app )
    {
#       if USE_OPTICK
            g_appPtr = app;
#       else //USE_OPTICK
            DIVIDE_UNUSED(app);
#       endif //USE_OPTICK
    }

    void Initialise()
    {
#       if USE_OPTICK
#           if defined(ENABLE_MIMALLOC)
                OPTICK_SET_MEMORY_ALLOCATOR([](size_t size) -> void*
                                             {
                                                 return mi_new(size);
                                             },
                                             []( void* p )
                                             {
                                                 mi_free(p);
                                             },
                                             []()
                                             {
                                                 // Thread allocator
                                                 NOP();
                                             })
#           endif //ENABLE_MIMALLOC
            OPTICK_SET_STATE_CHANGED_CALLBACK( OnOptickStateChanged )
#       endif //USE_OPTICK
    }

    void Shutdown()
    {
#       if USE_OPTICK
            g_optickCaptureActive.store( false, std::memory_order_release );
            g_appPtr = nullptr;
            OPTICK_SHUTDOWN()
#       endif //USE_OPTICK
    }

    void OnThreadStart( const std::string_view threadName )
    {
#       if USE_OPTICK
            OPTICK_START_THREAD(threadName.data())
#       else //USE_OPTICK
            DIVIDE_UNUSED(threadName);
#       endif //USE_OPTICK
    }
    void OnThreadStop()
    {
#       if USE_OPTICK
            OPTICK_STOP_THREAD()
#       endif //USE_OPTICK
    }
}; //namespace Divide::Profiler
