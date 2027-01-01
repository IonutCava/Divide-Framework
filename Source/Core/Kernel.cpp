// Copyright (c) 2026 DIVIDE-Studio

#include "Headers/Kernel.h"
#include "Headers/Configuration.h"
#include "Headers/PlatformContext.h"
#include "Headers/RenderResolution.h"
#include "Headers/RenderSmokeTest.h"
#include "Headers/StartupLaunch.h"
#include "Headers/ThreadPoolSizing.h"
#include "Headers/WindowManager.h"

#include "Core/Debugging/Headers/DebugInterface.h"
#include "Core/Time/Headers/ApplicationTimer.h"
#include "Core/Time/Headers/ProfileTimer.h"
#include "Editor/Headers/Editor.h"
#include "GUI/Headers/GUI.h"
#include "GUI/Headers/GUISplash.h"
#include "Managers/Headers/FrameListenerManager.h"
#include "Managers/Headers/RenderPassManager.h"
#include "Managers/Headers/ProjectManager.h"
#include "Scenes/Headers/SceneEnvironmentProbePool.h"
#include "Physics/Headers/PXDevice.h"
#include "Platform/Audio/Headers/SFXDevice.h"
#include "Platform/File/Headers/FileWatcherManager.h"
#include "Platform/Headers/SDLEventManager.h"
#include "Platform/Headers/PlatformRuntime.h"
#include "Platform/Video/Headers/CommandMemory.h"
#include "Platform/Video/Headers/GFXRTPool.h"
#include "Platform/Video/Headers/GFXDevice.h"
#include "Platform/Video/Shaders/Headers/WarmupCounters.h"
#include "Platform/Video/Shaders/Headers/WarmupRevealGate.h"
#include "Geometry/Material/Headers/ShaderComputeQueue.h"
#include "Platform/Video/Textures/Headers/Texture.h"
#include "Rendering/Camera/Headers/Camera.h"
#include "Rendering/Camera/Headers/CameraAnimator.h"
#include "Resources/Headers/ResourceCache.h"
#include "Scripting/Headers/Script.h"
#include "Utility/Headers/DDSCache.h"
#include "Utility/Headers/XMLParser.h"
#include "Utility/Headers/Localization.h"

#include <ctime>

namespace Divide
{

namespace
{
    constexpr U32 g_printTimerBase = 15u;
    ThreadPoolSizing::Counts g_threadPoolSizes = ThreadPoolSizing::Calculate( ThreadPoolSizing::MIN_TOTAL_WORKERS );

    U32 g_printTimer = g_printTimerBase;

    [[nodiscard]] FColour4 SplashBackgroundColour( const PlatformContext& context )
    {
        if ( context.hasEditor() )
        {
            if ( const std::optional<FColour4> editorBackgroundColour = context.editor().splashBackgroundColour() )
            {
                return *editorBackgroundColour;
            }
        }

        return { 0.12f, 0.12f, 0.12f, 1.f };
    }
};

size_t Kernel::TotalThreadCount( const TaskPoolType type ) noexcept
{
    switch ( type )
    {
        default:                          DIVIDE_UNEXPECTED_CALL();
        case TaskPoolType::ASSET_LOADER:  return g_threadPoolSizes._assetLoad;
        case TaskPoolType::RENDERER:      return g_threadPoolSizes._render;
        case TaskPoolType::LOW_PRIORITY:  return g_threadPoolSizes._lowPriority;
        case TaskPoolType::HIGH_PRIORITY: return g_threadPoolSizes._highPriority;
        case TaskPoolType::COUNT:         break;
    }

    return g_threadPoolSizes._assetLoad +
           g_threadPoolSizes._render +
           g_threadPoolSizes._lowPriority +
           g_threadPoolSizes._highPriority;
}

size_t Kernel::RuntimeAssetLoaderThreadCount() noexcept
{
    return g_threadPoolSizes._asset;
}

Kernel::Kernel(const EngineCommandLine& commandLine, Application& parentApp)
    : _platformContext(parentApp)
    , _appLoopTimerMain(Time::ADD_TIMER("Main Loop Timer"))
    , _appLoopTimerInternal(Time::ADD_TIMER("Internal Main Loop Timer"))
    , _frameTimer(Time::ADD_TIMER("Total Frame Timer"))
    , _appIdleTimer(Time::ADD_TIMER("Loop Idle Timer"))
    , _appScenePass(Time::ADD_TIMER("Loop Scene Pass Timer"))
    , _sceneUpdateTimer(Time::ADD_TIMER("Scene Update Timer"))
    , _sceneUpdateLoopTimer(Time::ADD_TIMER("Scene Update Loop timer"))
    , _cameraMgrTimer(Time::ADD_TIMER("Camera Manager Update Timer"))
    , _flushToScreenTimer(Time::ADD_TIMER("Flush To Screen Timer"))
    , _preRenderTimer(Time::ADD_TIMER("Pre-render Timer"))
    , _postRenderTimer(Time::ADD_TIMER("Post-render Timer"))
    , _splashScreenUpdating( false )
    , _commandLine(commandLine)
{
    _platformContext.init(*this);
    InitConditionalWait(_platformContext);

    _appLoopTimerMain.addChildTimer(_appLoopTimerInternal);
    _appLoopTimerInternal.addChildTimer(_appIdleTimer);
    _appLoopTimerInternal.addChildTimer(_frameTimer);
    _frameTimer.addChildTimer(_appScenePass);
    _appScenePass.addChildTimer(_cameraMgrTimer);
    _appScenePass.addChildTimer(_sceneUpdateTimer);
    _appScenePass.addChildTimer(_flushToScreenTimer);
    _flushToScreenTimer.addChildTimer(_preRenderTimer);
    _flushToScreenTimer.addChildTimer(_postRenderTimer);
    _sceneUpdateTimer.addChildTimer(_sceneUpdateLoopTimer);

    _projectManager    = std::make_unique<ProjectManager>(*this);
    _renderPassManager = std::make_unique<RenderPassManager>(*this, _platformContext.gfx());
}

Kernel::~Kernel()
{
    DIVIDE_ASSERT(projectManager() == nullptr && renderPassManager() == nullptr, "Kernel destructor: not all resources have been released properly!");

    for (Time::ProfileTimer* timer : _renderTimer)
    {
        Time::ProfileTimer::removeTimer(*timer);
    }

    for (Time::ProfileTimer* timer : { &_appLoopTimerMain,
                                       &_appLoopTimerInternal,
                                       &_frameTimer,
                                       &_appIdleTimer,
                                       &_appScenePass,
                                       &_sceneUpdateTimer,
                                       &_sceneUpdateLoopTimer,
                                       &_cameraMgrTimer,
                                       &_flushToScreenTimer,
                                       &_preRenderTimer,
                                       &_postRenderTimer })
    {
        Time::ProfileTimer::removeTimer(*timer);
    }
}

void Kernel::startSplashScreen()
{
    bool expected = false;
    if (!_splashScreenUpdating.compare_exchange_strong(expected, true))
    {
        return;
    }

    _splashShown = false;

    _platformContext.sfx().setMusicPlaybackReady( false );

    DisplayWindow& window = _platformContext.mainWindow();
    window.changeType(WindowType::WINDOW);
    window.decorated(false);
    auto ret = window.setDimensions(_platformContext.config().runtime.splashScreenSize);
    DIVIDE_UNUSED(ret);

    window.centerWindowPosition();
    window.hidden(false);
    SDLEventManager::pollEvents();

    _splashScreen = std::make_unique<GUISplash>( Config::Startup::SPLASH_IMAGE_NAME,
                                                 _platformContext.config().runtime.splashScreenSize );

    _platformContext.app().windowManager().drawToWindow(window);
    _splashStartUS = Time::App::ElapsedMicroseconds();
    renderSplash( window.getDrawableSize() );
    if ( _platformContext.app().windowManager().flushWindow() )
    {
        onSplashPresented();
    }

    _splashLastDrawableSize = {};
    _splashStableFrames = 0u;
    _splashScenePresentationPending = false;
    _splashScenePresented = false;
    _splashRevealTimedOut = false;

    // From here the splash is re-presented every frame until the scene is revealed.
    _splashPresenting = true;
}

void Kernel::stopSplashScreen()
{
    Warmup::GetRevealGate().release();
    revealMainWindowAfterHandoff();
    _splashPresenting = false;
    _splashScreenUpdating = false;
    _splashScenePresentationPending = false;
    const DisplayWindow& window = _platformContext.mainWindow();
    const auto& backBuffer = _platformContext.gfx().renderTargetPool().getRenderTarget( RenderTargetNames::BACK_BUFFER );
    const SizeChangeParams resolution{
        .winGUID = window.getGUID(),
        .width = to_U16( backBuffer->getWidth() ),
        .height = to_U16( backBuffer->getHeight() ),
        .isFullScreen = window.fullscreen(),
        .isMainWindow = true
    };
    _platformContext.gui().onResolutionChange( resolution );
    _splashScreen.reset();
}

void Kernel::applyMainWindowChrome(const bool editorTitleBand)
{
    DisplayWindow& window = _platformContext.mainWindow();
    const bool customChrome = window.customChrome(editorTitleBand && !_platformContext.config().runtime.windowTitleBar);
    // Fullscreen has no decoration; the switch back to a window applies it
    if (window.type() == WindowType::WINDOW)
    {
        window.decorated(!customChrome);
    }
}

void Kernel::restoreMainWindowGeometry()
{
    DisplayWindow& window = _platformContext.mainWindow();
    const vec2<U16> previousDimensions = window.getPreviousDimensions();

    // Restore the windowed geometry while still windowed: setDimensions would otherwise
    // replace the exclusive mode or drop borderless fullscreen back to a window.
    applyMainWindowChrome(_openEditorAtStartup);
    auto ret = window.setDimensions(previousDimensions);
    DIVIDE_UNUSED(ret);
    window.setPosition(int2(-1));
    window.changeToPreviousType();

    if ( window.type() == WindowType::WINDOW &&
         ( _platformContext.config().runtime.maximizeOnStart || _openEditorAtStartup ) )
    {
        window.maximized(true);
    }
    SDLEventManager::pollEvents();
}

// Zero opacity rather than hiding: the window stays shown, so maximizing and the swapchain resize finish while it is
// invisible. A hidden window may defer the maximize until it is shown, which would resize it in view.
void Kernel::hideMainWindowForHandoff() noexcept
{
    DisplayWindow& window = _platformContext.mainWindow();
    _splashHandoffOpacity = window.opacity();
    window.opacity( 0u );
    _splashHiddenForHandoff = window.opacity() == 0u;
}

void Kernel::revealMainWindowAfterHandoff() noexcept
{
    if ( !_splashHiddenForHandoff )
    {
        return;
    }

    constexpr U8 maxRestoreAttempts = 3u;
    DisplayWindow& window = _platformContext.mainWindow();
    for ( U8 attempt = 0u; attempt < maxRestoreAttempts; ++attempt )
    {
        window.opacity( _splashHandoffOpacity );
        if ( window.opacity() == _splashHandoffOpacity )
        {
            _splashHiddenForHandoff = false;
            return;
        }
    }

    Console::errorfn( LOCALE_STR( "ERROR_KERNEL_FAILED_RESTORE_MAIN_WINDOW_OPACITY_AFTER" ),
                      maxRestoreAttempts );
}

void Kernel::idle(const bool fast, const U64 deltaTimeUSGame, const U64 deltaTimeUSApp )
{
    PROFILE_SCOPE_AUTO( Profiler::Category::IO );

    if constexpr(!Config::Build::IS_SHIPPING_BUILD)
    {
        Locale::Idle();
    }

    _platformContext.idle(fast, deltaTimeUSGame, deltaTimeUSApp );

    _projectManager->idle();
    Script::idle();

    if (!fast && --g_printTimer == 0) {
        Console::Flush();
        g_printTimer = g_printTimerBase;
    }

    applyPause();

    if ( ( _splashPresenting.load( std::memory_order_acquire ) && !_splashScenePresented ) ||
         RenderSmokeTest::FreezeSimulationRequested() ) [[unlikely]]
    {
        _timingData.freezeGameTime( true );
    }
}

void Kernel::applyPause() noexcept
{
    if constexpr ( Config::Build::ENABLE_EDITOR )
    {
        const Editor& editor = _platformContext.editor();
        const bool freezeLoopTime = _paused || ( editor.inEditMode() && editor.stepQueue() == 0u );
        _timingData.freezeGameTime( freezeLoopTime );
        _platformContext.app().mainLoopPaused( freezeLoopTime );
    }
}

void Kernel::togglePause()
{
    if constexpr ( Config::Build::ENABLE_EDITOR )
    {
        Editor& editor = _platformContext.editor();
        if ( editor.running() )
        {
            Attorney::EditorKernel::simulationPaused( editor, !editor.simulationPaused() );
            return;
        }
    }

    _paused = !_paused;
    _timingData.freezeGameTime( _paused );
}

void Kernel::updateLoopTiming()
{
    if ( _splashPresenting.load( std::memory_order_acquire ) ) [[unlikely]]
    {
        _timingData.freezeGameTime( !_splashScenePresented || _platformContext.app().mainLoopPaused() ||
                                    RenderSmokeTest::FreezeSimulationRequested() );
    }

    const U64 elapsedUS = to_U64( Time::App::ElapsedMicroseconds() );
    if ( RenderSmokeTest::FixedCaptureStepRequested() ) [[unlikely]]
    {
        if ( RenderSmokeTest::SceneReady() && !_platformContext.mainWindow().minimized() && !_platformContext.app().freezeRendering() )
        {
            RenderSmokeTest::UpdateCaptureTiming( _timingData, elapsedUS, RenderSmokeTest::PresentCount() );
        }
        else
        {
            // Allow splash and loading work to run without advancing the capture clock.
            RenderSmokeTest::SkipCaptureFrame();
            _timingData.update( elapsedUS, 0u );
        }
        return;
    }

    const U64 frameTimeUS = _platformContext.gfx().canRender() ? _frameClock.advance( elapsedUS ) : elapsedUS;
    _timingData.update( frameTimeUS, FIXED_UPDATE_RATE_US );
}

void Kernel::onLoop()
{
    const U64 frameStartNS = SDL_GetTicksNS();
    _mainThreadTimings.beginFrame( frameStartNS );
    PROFILE_SCOPE_AUTO( Profiler::Category::IO );

    Warmup::GetCounters().frameStarted( to_U64( Time::App::ElapsedMicroseconds() ) );

    {
        Time::ScopedTimer timer(_appLoopTimerMain);

        ResourceCache::OnFrameStart();
        if ( RenderSmokeTest::Enabled() ) [[unlikely]]
        {
            RenderSmokeTest::BeginFrame();
        }

        if (!keepAlive())
        {
            // exiting the rendering loop will return us to the last control point
            _platformContext.app().mainLoopActive(false);

            if ( projectManager()->sceneSaveCacheEnabled() )
            {
                // An earlier autosave may be queued behind conversions that take minutes
                ImageTools::DDSCache::CancelWrites();
                DIVIDE_EXPECTED_CALL( projectManager()->saveActiveScene( true, false ) );
            }

            return;
        }

        if constexpr(!Config::Build::IS_SHIPPING_BUILD)
        {
            // Check for any file changes (shaders, scripts, etc)
            FileWatcherManager::update();
        }

        _platformContext.app().timer().update();

        keepAlive(true);

        updateLoopTiming();

        FrameEvent evt = {};
        evt._time._app._currentTimeUS = _timingData.appCurrentTimeUS();
        evt._time._app._deltaTimeUS = _timingData.appTimeDeltaUS();

        evt._time._game._currentTimeUS += _timingData.gameCurrentTimeUS();
        evt._time._game._deltaTimeUS = _timingData.gameTimeDeltaUS();

        {
            _platformContext.componentMask( to_base( PlatformContext::SystemComponentType::ALL ) );
#if DVD_ALLOCATION_TRACKING
            struct ScopedMidFrameTracker
            {
                bool _armed{ false };
                bool _suspended{ false };
                bool _ended{ false };
                Memory::FrameAllocationSnapshot* _snapshotOut{ nullptr };

                ScopedMidFrameTracker( const ScopedMidFrameTracker& ) = delete;
                ScopedMidFrameTracker& operator=( const ScopedMidFrameTracker& ) = delete;

                explicit ScopedMidFrameTracker( Memory::FrameAllocationSnapshot* snapshotOut ) noexcept
                    : _snapshotOut( snapshotOut )
                {
                }

                void begin() noexcept
                {
                    _armed = ( Attorney::AllocationTrackerKernel::BeginMidFrameTracking() != 0u );
                }

                void suspend() noexcept
                {
                    if ( _armed && !_suspended )
                    {
                        _suspended = true;
                        Attorney::AllocationTrackerKernel::SuspendMidFrameTracking();
                    }
                }

                void end( const bool frameEndOk, const U8 fixedSteps ) noexcept
                {
                    if ( _armed && !_ended )
                    {
                        if ( !_suspended )
                        {
                            _suspended = true;
                            Attorney::AllocationTrackerKernel::SuspendMidFrameTracking();
                        }
                        _ended = true;
                        const Memory::FrameAllocationSnapshot snap =
                            Attorney::AllocationTrackerKernel::EndMidFrameTracking( frameEndOk, fixedSteps );
                        if ( _snapshotOut != nullptr )
                        {
                            *_snapshotOut = snap;
                        }
                    }
                }

                ~ScopedMidFrameTracker() noexcept
                {
                    end( false, 0u );
                }
            };

            const bool smokeAllocsActive = RenderSmokeTest::MidFrameAllocsActive();
            const U32 smokePresentsBefore = smokeAllocsActive ? RenderSmokeTest::PresentCount() : 0u;
            const bool inSmokeMeasureWindow =
                smokeAllocsActive && RenderSmokeTest::InMidFrameAllocMeasurementWindow( smokePresentsBefore );

            bool diagSceneLoaded = false;
            bool diagWantArm = false;
            ScopedMidFrameTracker midFrameTracker{ &_lastAllocationSnapshot };
            bool frameStartedOk = false;
            bool wasMinimized = false;
            bool attemptArmed = false;
            _lastFrameFixedSteps = 0u;
#endif
            {
                Time::ScopedTimer timer3(_frameTimer);

#if DVD_ALLOCATION_TRACKING
                frameStartedOk = frameListenerMgr().createAndProcessEvent(FrameEventType::FRAME_EVENT_STARTED, evt);
                if ( !frameStartedOk )
                {
                    keepAlive(false);
                }

                if ( !RenderSmokeTest::Enabled() && Memory::RuntimeAllocationTrackingEnabled() )
                {
                    const Scene* activeScene =
                        ( _projectManager != nullptr && _projectManager->loadComplete() && _projectManager->activeProject() != nullptr )
                            ? _projectManager->activeProject()->getActiveScene()
                            : nullptr;
                    if ( activeScene != nullptr )
                    {
                        diagSceneLoaded = true;
                        const I64 sceneGUID = activeScene->getGUID();
                        if ( sceneGUID != _diagAllocSceneGUID )
                        {
                            _diagAllocSceneGUID = sceneGUID;
                            _diagAllocWarmupFrames = 0u;
                            _lastAllocationSnapshot = {};
                        }
                        diagWantArm = platformContext().debug().enabled() &&
                                      _diagAllocWarmupFrames >= Config::AllocationTracking::SMOKE_WARMUP_PRESENTS;
                    }
                    else
                    {
                        _diagAllocSceneGUID = -1;
                        _diagAllocWarmupFrames = 0u;
                        _lastAllocationSnapshot = {};
                    }
                }

                wasMinimized = _platformContext.mainWindow().minimized();
                if ( ( inSmokeMeasureWindow || diagWantArm ) && frameStartedOk && !wasMinimized )
                {
                    attemptArmed = true;
                    midFrameTracker.begin();
                }
#else
                if (!frameListenerMgr().createAndProcessEvent(FrameEventType::FRAME_EVENT_STARTED, evt))
                {
                    keepAlive(false);
                }
#endif

                if (!mainLoopScene(evt))
                {
                    keepAlive(false);
                }

#if DVD_ALLOCATION_TRACKING
                midFrameTracker.suspend();
#endif

                // Launch the FRAME_PROCESS event (a.k.a. the frame processing has ended event)
                if (!frameListenerMgr().createAndProcessEvent(FrameEventType::FRAME_EVENT_PROCESS, evt))
                {
                    keepAlive(false);
                }
            }

#if DVD_ALLOCATION_TRACKING
            const bool frameEndedOk = frameListenerMgr().createAndProcessEvent(FrameEventType::FRAME_EVENT_ENDED, evt);
            if ( !frameEndedOk )
            {
                keepAlive(false);
            }

            midFrameTracker.end( frameEndedOk, _lastFrameFixedSteps );

            if ( inSmokeMeasureWindow )
            {
                const U32 smokePresentsAfter = RenderSmokeTest::PresentCount();
                if ( attemptArmed )
                {
                    Memory::FrameAllocationSnapshot sample = _lastAllocationSnapshot;
                    if ( !midFrameTracker._armed )
                    {
                        sample = Memory::FrameAllocationSnapshot{};
                        sample._valid = false;
                        sample._failureFlags = Memory::COVERAGE_SESSION_POISONED;
                        sample._fixedSteps = _lastFrameFixedSteps;
                        _lastAllocationSnapshot = sample;
                    }
                    RenderSmokeTest::RecordAllocationSample( sample, smokePresentsBefore, smokePresentsAfter );
                }
                else
                {
                    RenderSmokeTest::RecordUnarmedLoop( smokePresentsBefore, smokePresentsAfter, frameStartedOk, wasMinimized );
                }
            }
            else if ( !RenderSmokeTest::Enabled() && diagSceneLoaded && frameStartedOk && !wasMinimized &&
                      _diagAllocWarmupFrames < Config::AllocationTracking::SMOKE_WARMUP_PRESENTS )
            {
                ++_diagAllocWarmupFrames;
            }

            if ( midFrameTracker._armed )
            {
                PROFILE_TAG( "AllocDisallowedCount", _lastAllocationSnapshot._disallowed._count );
                PROFILE_TAG( "AllocDisallowedBytes", _lastAllocationSnapshot._disallowed._bytes );
            }
#else
            if (!frameListenerMgr().createAndProcessEvent(FrameEventType::FRAME_EVENT_ENDED, evt))
            {
                keepAlive(false);
            }
#endif

            if ( RenderSmokeTest::Enabled() && RenderSmokeTest::ReadyToStop() ) [[unlikely]]
            {
                if ( RenderSmokeTest::PerfModeRequested() )
                {
                    const GFX::CommandMemory::Stats stats = GFX::CommandMemory::GetStats();
                    Console::printfn( "[CommandMemory] heapAllocs={} liveBytes={} retainedBytes={}",
                                      stats._heapAllocations, stats._liveBytes, stats._retainedBytes );
                }
                _platformContext.app().RequestShutdown( false );
            }

            if (_platformContext.app().RestartRequested() || _platformContext.app().ShutdownRequested() )
            {
                keepAlive(false);
            }

            const ErrorCode err = _platformContext.app().errorCode();

            if (err != ErrorCode::NO_ERR)
            {
                Console::errorfn(LOCALE_STR("GENERIC_ERROR"), TypeUtil::ErrorCodeToString(err));
                keepAlive(false);
            }
        }

        if (platformContext().debug().enabled())
        {
            static bool statsEnabled = false;
            // Turn on perf metric measuring 2 seconds before perf dump
            if (GFXDevice::FrameCount() % (Config::TARGET_FRAME_RATE * Time::Seconds<U16>(8u)) == 0u)
            {
                statsEnabled = platformContext().gfx().queryPerformanceStats();
                platformContext().gfx().queryPerformanceStats(true);
            }
            // Our stats should be up to date now
            if (GFXDevice::FrameCount() % (Config::TARGET_FRAME_RATE * Time::Seconds<U16>(10u)) == 0u)
            {
#               if ENABLE_FUNCTION_PROFILING || DVD_ALLOCATION_TRACKING
                    Console::printfn(platformContext().debug().output().c_str());
#               endif //ENABLE_FUNCTION_PROFILING || DVD_ALLOCATION_TRACKING

                if (!statsEnabled)
                {
                    platformContext().gfx().queryPerformanceStats(false);
                }
            }

#           if ENABLE_FUNCTION_PROFILING || DVD_ALLOCATION_TRACKING
                if (GFXDevice::FrameCount() % (Config::TARGET_FRAME_RATE / 2) == 0u)
                {
                    _platformContext.gui().modifyText("ProfileData", platformContext().debug().output(), true);
                }
#           endif //ENABLE_FUNCTION_PROFILING || DVD_ALLOCATION_TRACKING
        }

        if constexpr(!Config::Build::IS_SHIPPING_BUILD)
        {
            if (GFXDevice::FrameCount() % (Config::TARGET_FRAME_RATE / 8) == 0u)
            {
                F32 fps = 0.f, frameTime = 0.f;
                _platformContext.app().timer().getFrameRateAndTime(fps, frameTime);
                DIVIDE_UNUSED(frameTime);
                const Project& activeProject = *_projectManager->activeProject();
                const Str<256>& activeSceneName = activeProject.getActiveScene()->resourceName();
                constexpr const char* buildType = Config::Build::IS_DEBUG_BUILD ? "DEBUG" : Config::Build::IS_PROFILE_BUILD ? "PROFILE" : "RELEASE";
                // The window title stays the framework name; the editor shows this status in its menu bar.
                _frameStatus._fps = fps;
                _frameStatus._cpuTimeMS = Time::MicrosecondsToMilliseconds<F32>(_appLoopTimerMain.getLast());
                _frameStatus._gpuTimeMS = _platformContext.gfx().getPerformanceMetrics()._gpuTimeInMS;
                _frameStatus._alpha = _timingData.alpha();
                _frameStatus._runtimeSeconds = to_U32(std::round(Time::App::ElapsedSeconds()));
                _frameStatus._updateLoops = _timingData.updateLoops();
                Util::StringFormatTo(_frameStatus._prefix,
                                     "[{} / {}] - [{}] - [{}]",
                                     activeProject.id()._name.c_str(),
                                     activeSceneName.c_str(),
                                     buildType,
                                     Names::renderAPI[to_base(_platformContext.gfx().renderAPI())]);
            }
        }

        {
            Time::ScopedTimer timer2(_appIdleTimer);
            idle(false, evt._time._game._deltaTimeUS, evt._time._app._deltaTimeUS );
        }

        ResourceCache::OnFrameEnd();
        Memory::OnFrameEnd();
    }

    if ( !_platformContext.gfx().canRender() )
    {
        // frameRateLimit is about pictures. Without them a lower limit could only make ticks late, and no limit would keep a core busy
        const U64 elapsedUS = Time::NanosecondsToMicroseconds<U64>( SDL_GetTicksNS() - frameStartNS );
        SDL_DelayNS( Time::MicrosecondsToNanoseconds<U64>( _timingData.waitForNextTickUS( elapsedUS ) ) );
        return;
    }

    const I16 frameLimit = _platformContext.config().runtime.frameRateLimit;
    if ( frameLimit > 0 )
    {
        constexpr U64 secondNS = Time::SecondsToNanoseconds<U64>( 1u );
        const U64 targetNS = secondNS / to_U64( frameLimit );
        const U64 elapsedNS = SDL_GetTicksNS() - frameStartNS;
        if ( elapsedNS < targetNS )
        {
            const Time::ScopedMainThreadPhase phase{ _mainThreadTimings, Time::MainThreadPhase::FRAME_LIMIT };
            SDL_DelayPrecise( targetNS - elapsedNS );
        }
    }
}

void Kernel::recordSimulationPerf( const U64 frameTickUS )
{
    // Means per simulated frame over the interval, then reset. Frozen and minimised frames run no ticks and are not counted.
    constexpr U32 LOG_INTERVAL = 64u;

    _simulationPerf._totalUS += frameTickUS;
    _simulationPerf._maxFrameUS = std::max( _simulationPerf._maxFrameUS, frameTickUS );
    if ( ++_simulationPerf._frames < LOG_INTERVAL )
    {
        return;
    }

    const SimulationPerfCounters& perf = _simulationPerf;
    Console::printfn( "[PerfMetrics] simulation frames={} ticks={} tickHz={} frameMS mean={:.3f} max={:.3f} tickMS mean={:.3f} max={:.3f}",
                      perf._frames,
                      perf._ticks,
                      TICKS_PER_SECOND,
                      Time::MicrosecondsToMilliseconds<D64>( perf._totalUS ) / to_D64( perf._frames ),
                      Time::MicrosecondsToMilliseconds<D64>( perf._maxFrameUS ),
                      perf._ticks > 0u ? Time::MicrosecondsToMilliseconds<D64>( perf._totalUS ) / to_D64( perf._ticks ) : 0.0,
                      Time::MicrosecondsToMilliseconds<D64>( perf._maxTickUS ) );
    _simulationPerf = {};
}

bool Kernel::mainLoopScene(FrameEvent& evt)
{
    PROFILE_SCOPE_AUTO( Profiler::Category::IO );

    if ( _splashScenePresented && _splashPresenting.load( std::memory_order_acquire ) ) [[unlikely]]
    {
        stopSplashScreen();
    }

    Time::ScopedTimer timer(_appScenePass);
    {
        const Time::ScopedMainThreadPhase cameraPhase{ _mainThreadTimings, Time::MainThreadPhase::SIMULATION };
        Time::ScopedTimer timer2(_cameraMgrTimer);
        // Update cameras. Always use app timing as pausing time would freeze the cameras in place
        // ToDo: add a speed slider in the editor -Ionut
        Camera::Update( evt._time._app._deltaTimeUS );
    }

    // A minimised window stops the game, but a host has to keep running for the others
    if (_platformContext.mainWindow().minimized() && _platformContext.gfx().canRender())
    {
#if DVD_ALLOCATION_TRACKING
        Attorney::AllocationTrackerKernel::MarkMinimizedWhileArmed();
#endif
        idle(false, 0u, evt._time._app._deltaTimeUS );
        // Nothing is drawn while minimised: wait for the next window event instead of spinning the loop
        SDLEventManager::waitForEvents( Config::Window::MINIMIZED_EVENT_WAIT_MS );
        return true;
    }

    const Time::ScopedMainThreadPhase simulationPhase{ _mainThreadTimings, Time::MainThreadPhase::SIMULATION };
    // Update windows and get input events before the simulation ticks, so this frame's ticks see this frame's input
    _mainThreadTimings.inputRead( SDL_GetTicksNS() );
    SDLEventManager::pollEvents();

    const bool fixedCaptureStep = RenderSmokeTest::FixedCaptureStepRequested();
    bool editorStepPresent = false;
    // Frame-local so freezeRendering (which skips the reset below) cannot reuse last frame's tick count for camera tracks
    U8 cameraSimTicksThisFrame = 0u;

    if (!_platformContext.app().freezeRendering())
    {
        {
            const Memory::ScopedAllocationTag allocTag{ Memory::AllocationPhase::SIMULATION };
            Time::ScopedTimer timer2(_sceneUpdateTimer);

            const U8 playerCount = _projectManager->activePlayerCount();

            _timingData.updateLoops(0u);

            const bool measureTicks = RenderSmokeTest::PerfModeRequested();
            U64 frameTickUS = 0u;

            {
                PROFILE_SCOPE("GUI Update", Profiler::Category::IO );
                const Memory::ScopedAllocationTag guiTag{ Memory::AllocationPhase::SCENE_UI };
                _projectManager->activeProject()->getActiveScene()->processGUI( evt._time._game._deltaTimeUS, evt._time._app._deltaTimeUS );
            }

            if constexpr ( Config::Build::ENABLE_EDITOR )
            {
                // An editor step unpauses game time for one present: run exactly one game tick for it,
                // whatever real time has accumulated, so every step advances the simulation by one tick.
                if ( _platformContext.editor().inEditMode() && evt._time._game._deltaTimeUS > 0u )
                {
                    _timingData.accumulator( FIXED_UPDATE_RATE_US );
                    editorStepPresent = true;
                    Attorney::EditorKernel::OnSimulationStepTicked( _platformContext.editor() );
                }
            }

            while (_timingData.accumulator() >= FIXED_UPDATE_RATE_US)
            {
                PROFILE_SCOPE("Run Update Loop", Profiler::Category::IO);
                // Everything inside here should use fixed timesteps, apart from GFX updates which should use both!
                // Some things (e.g. tonemapping) need to resolve even if the simulation is paused (might not remain true in the future)
                const auto tickStart = measureTicks ? std::chrono::steady_clock::now() : std::chrono::steady_clock::time_point{};

                if (_timingData.updateLoops() == 0u)
                {
                    _sceneUpdateLoopTimer.start();
                }

                for (U8 i = 0u; i < to_U8(TaskPoolType::COUNT); ++i)
                {
                    Attorney::MainThreadTaskPool::flushCallbackQueue(_platformContext.taskPool(static_cast<TaskPoolType>(i)));
                }

                updateInputPlayback();

                {
                    PROFILE_SCOPE("Process input", Profiler::Category::IO );
                    _mainThreadTimings.inputUsed();
                    for (U8 i = 0u; i < playerCount; ++i) {
                        PROFILE_TAG("Player index", i);
                        _projectManager->activeProject()->getActiveScene()->processInput(_projectManager->playerSlot(i), evt._time._game._deltaTimeUS, evt._time._app._deltaTimeUS );
                    }
                }

                {
                    PROFILE_SCOPE("Process scene events", Profiler::Category::IO );
                    _projectManager->activeProject()->getActiveScene()->processTasks( evt._time._game._deltaTimeUS, evt._time._app._deltaTimeUS );
                }

                // Update the scene state based on current time (e.g. animation matrices)
                _projectManager->updateSceneState( evt._time._game._deltaTimeUS, evt._time._app._deltaTimeUS );
                if ( RenderSmokeTest::Enabled() ) [[unlikely]]
                {
                    RenderSmokeTest::RecordTick( evt._time._game._deltaTimeUS == 0u );
                }
                if ( fixedCaptureStep )
                {
                    _platformContext.sfx().advanceOfflineMix( evt._time._game._deltaTimeUS );
                }
                else
                {
                    Attorney::GFXDeviceKernel::update( _platformContext.gfx(), evt._time._game._deltaTimeUS, evt._time._app._deltaTimeUS );
                }

                if ( measureTicks ) [[unlikely]]
                {
                    const U64 tickUS = to_U64( std::chrono::duration_cast<std::chrono::microseconds>( std::chrono::steady_clock::now() - tickStart ).count() );
                    frameTickUS += tickUS;
                    _simulationPerf._maxTickUS = std::max( _simulationPerf._maxTickUS, tickUS );
                    ++_simulationPerf._ticks;
                }

                const bool canTickAgain = _timingData.finishTick();
                ++_simulationTick;
                cameraSimTicksThisFrame = _timingData.updateLoops();

                if ( cameraSimTicksThisFrame == 1u )
                {
                    _sceneUpdateLoopTimer.stop();
                }
                if ( !canTickAgain )
                {
                    break;
                }
            }

            if ( measureTicks ) [[unlikely]]
            {
                recordSimulationPerf( frameTickUS );
            }
        }

        // Not while frozen: the age would only show how long the freeze lasts
        _mainThreadTimings.frameDrawn( GFXDevice::FrameCount() );
    }

    if ( fixedCaptureStep && !_timingData.freezeGameTime() ) [[unlikely]]
    {
        // Exposure and fades normally follow app time.
        const U64 stepUS = RenderSmokeTest::CapturePostFXStepUS( evt._time._game._currentTimeUS );
        Attorney::GFXDeviceKernel::update( _platformContext.gfx(), stepUS, stepUS );
    }

    if (GFXDevice::FrameCount() % (Config::TARGET_FRAME_RATE / Config::Networking::NETWORK_SEND_FREQUENCY_HZ) == 0)
    {
        U32 retryCount = 0;
        while (!Attorney::ProjectManagerKernel::networkUpdate(_projectManager.get(), GFXDevice::FrameCount()))
        {
            if (retryCount++ > Config::Networking::NETWORK_SEND_RETRY_COUNT)
            {
                break;
            }
        }
    }

    // A single step drains the accumulator, so alpha would show the pre-step pose.
    GFXDevice::FrameInterpolationFactor( editorStepPresent || fixedCaptureStep ? 1.f : _timingData.alpha() );

    _platformContext.gui().update( evt._time._game._deltaTimeUS );

    if constexpr(Config::Build::ENABLE_EDITOR)
    {
        _platformContext.editor().update( evt._time._app._deltaTimeUS );
    }

    _projectManager->updateCameraAnimations( to_U64( cameraSimTicksThisFrame ) * FIXED_UPDATE_RATE_US,
                                             evt._time._app._deltaTimeUS,
                                             _timingData.freezeGameTime() );

#if DVD_ALLOCATION_TRACKING
    _lastFrameFixedSteps = cameraSimTicksThisFrame;
#endif

    return presentToScreen(evt);
}

static void ComputeViewports(const Rect<I32>& mainViewport, vector<Rect<I32>>& targetViewports, const U8 count) {
    PROFILE_SCOPE_AUTO( Profiler::Category::Graphics );

    const I32 xOffset = mainViewport.x;
    const I32 yOffset = mainViewport.y;
    const I32 width   = mainViewport.z;
    const I32 height  = mainViewport.w;

    targetViewports.resize(count);
    if (count == 0) {
        return;
    } else if (count == 1) { //Single Player
        targetViewports[0].set(mainViewport);
        return;
    } else if (count == 2) { //Split Screen
        const I32 halfHeight = height / 2;
        targetViewports[0].set(xOffset, halfHeight + yOffset, width, halfHeight);
        targetViewports[1].set(xOffset, 0 + yOffset,          width, halfHeight);
        return;
    }

    // Basic idea (X - viewport):
    // Odd # of players | Even # of players
    // X X              |      X X
    //  X               |      X X
    //                  |
    // X X X            |     X X X 
    //  X X             |     X X X
    // etc
    // Always try to match last row with previous one
    // If they match, move the first viewport from the last row
    // to the previous row and add a new entry to the end of the
    // current row

    using ViewportRow = vector<Rect<I32>>;
    using ViewportRows = vector<ViewportRow>;
    ViewportRows rows;

    // Allocates storage for a N x N matrix of viewports that will hold numViewports
    // Returns N;
    const auto resizeViewportContainer = [&rows](const U32 numViewports) {
        //Try to fit all viewports into an appropriately sized matrix.
        //If the number of resulting rows is too large, drop empty rows.
        //If the last row has an odd number of elements, center them later.
        const U8 matrixSize = to_U8(minSquareMatrixSize(numViewports));
        rows.resize(matrixSize);
        std::for_each(std::begin(rows), std::end(rows), [matrixSize](ViewportRow& row) { row.resize(matrixSize); });

        return matrixSize;
    };

    // Remove extra rows and columns, if any
    const U8 columnCount = resizeViewportContainer(count);
    const U8 extraColumns = columnCount * columnCount - count;
    const U8 extraRows = extraColumns / columnCount;
    for (U8 i = 0u; i < extraRows; ++i) {
        rows.pop_back();
    }
    const U8 columnsToRemove = extraColumns - extraRows * columnCount;
    for (U8 i = 0u; i < columnsToRemove; ++i) {
        rows.back().pop_back();
    }

    const U8 rowCount = to_U8(rows.size());

    const I32 playerWidth = width / columnCount;
    const I32 playerHeight = height / to_I32(rowCount);

    for (U8 i = 0u; i < rowCount; ++i) {
        ViewportRow& row = rows[i];
        const I32 playerYOffset = playerHeight * (rowCount - i - 1);
        for (U8 j = 0; j < to_U8(row.size()); ++j) {
            const I32 playerXOffset = playerWidth * j;
            row[j].set(playerXOffset, playerYOffset, playerWidth, playerHeight);
        }
    }

    //Slide the last row to center it
    if (extraColumns > 0)
    {
        ViewportRow& lastRow = rows.back();
        const I32 screenMidPoint = width / 2;
        const I32 rowMidPoint = (to_I32(lastRow.size()) * playerWidth) / 2;
        const I32 slideFactor = screenMidPoint - rowMidPoint;
        for (Rect<I32>& viewport : lastRow) {
            viewport.x += slideFactor;
        }
    }

    U8 idx = 0u;
    for (const ViewportRow& row : rows) {
        for (const Rect<I32>& viewport : row) {
            targetViewports[idx++].set(viewport);
        }
    }
}

static Time::ProfileTimer& GetTimer(Time::ProfileTimer& parentTimer, vector<Time::ProfileTimer*>& timers, const U8 index, const char* name) {
    while (timers.size() < to_size(index) + 1)
    {
        timers.push_back(&Time::ADD_TIMER( Util::StringFormat<string>( "{} {}", name, timers.size() ).c_str() ));
        parentTimer.addChildTimer(*timers.back());
    }

    return *timers[index];
}

bool Kernel::presentToScreen(FrameEvent& evt) {
    PROFILE_SCOPE_AUTO( Profiler::Category::IO );

    Time::ScopedTimer time(_flushToScreenTimer);
    const Time::ScopedMainThreadPhase recordingPhase{ _mainThreadTimings, Time::MainThreadPhase::RECORDING };

    {
        Time::ScopedTimer time1(_preRenderTimer);
        if (!frameListenerMgr().createAndProcessEvent(FrameEventType::FRAME_PRERENDER, evt)) {
            return false;
        }
    }

    const U8 playerCount = _projectManager->activePlayerCount();
    U8       viewCount   = playerCount;
    if constexpr ( Config::Build::ENABLE_EDITOR )
    {
        viewCount = SceneViewCamera::ViewCount( viewCount, _platformContext.editor().editingCamera() );
    }

    const auto& backBufferRT = _platformContext.gfx().renderTargetPool().getRenderTarget( RenderTargetNames::BACK_BUFFER );
    const Rect<I32> mainViewport{0, 0, to_I32(backBufferRT->getWidth()), to_I32(backBufferRT->getHeight())};
    
    if ( _prevViewport != mainViewport || _prevPlayerCount != viewCount )
    {
        for ( U8 i = _prevPlayerCount; i < viewCount; ++i )
        {
            _renderPassManager->onViewReturned( i );
        }
        ComputeViewports( mainViewport, _targetViewports, viewCount );
        _prevViewport.set( mainViewport );
        _prevPlayerCount = viewCount;
    }


    RenderPassManager::RenderParams renderParams{};
    renderParams._sceneRenderState = &_projectManager->activeProject()->getActiveScene()->state()->renderState();

    for ( U8 i = 0u; i < viewCount; ++i )
    {
        Attorney::ProjectManagerKernel::currentPlayerPass(_projectManager.get(), _projectManager->playerSlot(i));
        renderParams._playerPass = i;

        if (!frameListenerMgr().createAndProcessEvent(FrameEventType::FRAME_SCENERENDER_START, evt))
        {
            return false;
        }

        renderParams._targetViewport = _targetViewports[i];

        if ( _platformContext.gfx().canRender() )
        {
            Time::ProfileTimer& timer = GetTimer(_flushToScreenTimer, _renderTimer, i, "Render Timer");
            renderParams._parentTimer = &timer;
            Time::ScopedTimer time2(timer);
            _renderPassManager->render(renderParams);
        }

        if (!frameListenerMgr().createAndProcessEvent(FrameEventType::FRAME_SCENERENDER_END, evt))
        {
            return false;
        }
    }

    {
        Time::ScopedTimer time4(_postRenderTimer);
        if(!frameListenerMgr().createAndProcessEvent(FrameEventType::FRAME_POSTRENDER, evt))
        {
            return false;
        }
    }

    // Editing shows one view but keeps every player's timer
    while (_renderTimer.size() > playerCount)
    {
        Time::ProfileTimer::removeTimer(*_renderTimer.back());
        _renderTimer.pop_back();
    }

    if ( viewCount > 0u && RenderSmokeTest::Enabled() ) [[unlikely]]
    {
        // Keep the camera on the same sample during a pause.
        if ( !RenderSmokeTest::FixedCaptureStepRequested() || ( !_timingData.freezeGameTime() && !_platformContext.app().freezeRendering() ) )
        {
            RenderSmokeTest::MarkSceneFrame( _projectManager->activeProject()->getActiveScene()->sceneRuntimeUS() );
        }
    }

    // Keep the splash visible until the scene frame selected for handoff is presented.
    // That frame is sent through the normal scene path by GFXDevice::frameEnded().
    if ( _splashPresenting.load( std::memory_order_acquire ) && _splashScreen != nullptr ) [[unlikely]]
    {
        const vec2<U16> drawableSize = _platformContext.mainWindow().getDrawableSize();
        if ( drawableSize == _splashLastDrawableSize && drawableSize.width > 0u && drawableSize.height > 0u )
        {
            if ( _splashStableFrames < Config::Startup::SPLASH_REVEAL_STABLE_FRAMES )
            {
                ++_splashStableFrames;
            }
        }
        else
        {
            _splashStableFrames = 0u;
        }
        _splashLastDrawableSize = drawableSize;

        // Scene commands may have executed already. A cap waiver keeps this frame behind the splash.
        const bool sceneDrawn  = _splashShown && splashRevealReady();
        const bool workSettled = Warmup::GetRevealGate().endFrame( sceneDrawn,
                                                                   _platformContext.gfx().shaderComputeQueue().hasPendingWork(),
                                                                   to_U64( Time::App::ElapsedMicroseconds() ),
                                                                   Config::Startup::SPLASH_REVEAL_SETTLE_FRAMES,
                                                                   to_U64( Config::Startup::SPLASH_REVEAL_WORK_CAP_MS ) * 1000u );
        _splashScenePresentationPending = Config::Startup::ShouldPresentSceneFrame( _splashStableFrames, sceneDrawn && workSettled );
        if ( !_splashScenePresentationPending )
        {
            renderSplash( drawableSize );
        }
    }

    return true;
}

// Warm the scene behind the splash and reveal the editor/game only once the final-size
// window displays an actual scene frame (sky is enough).
void Kernel::warmup()
{
    Console::printfn(LOCALE_STR("START_RENDER_LOOP"));

    if ( _platformContext.gfx().canRender() )
    {
        _timingData.freezeGameTime(true);

        // Hide the window while it grows to its final geometry, then warm the scene until a settled scene frame is
        // presented; that frame reveals the window, so the resize and the scaled splash are never seen.
        hideMainWindowForHandoff();
        restoreMainWindowGeometry();
        warmupSplashUntilSceneReady();

        updateLoopTiming();

        if ( _splashScenePresented )
        {
            stopSplashScreen();
        }
    }
    else
    {
        // No splash is waiting for a first picture, so the simulation starts at once
        _platformContext.mainWindow().hidden(false);
        _timingData.freezeGameTime(false);
        updateLoopTiming();
    }

    if ( _startupAssetLoad )
    {
        _startupAssetLoad = false;
        _platformContext.endAssetLoad();
    }

    Attorney::ProjectManagerKernel::initPostLoadState( _projectManager.get(), _openEditorAtStartup );
    if ( RenderSmokeTest::Enabled() && keepAlive() && _projectManager->loadComplete() &&
         ( _splashScenePresented || !_platformContext.gfx().canRender() ) )
    {
        _platformContext.gfx().queueMaterialDebugFlag( RenderSmokeTest::MaterialView() );
        RenderSmokeTest::MarkSceneReady();
    }
}

void Kernel::warmupSplashUntilSceneReady()
{
    const D64 startUS = Time::App::ElapsedMicroseconds();
    constexpr D64 timeoutUS = to_D64( Config::Startup::SPLASH_REVEAL_TIMEOUT_MS ) * 1000.0;

    U32 frameIndex = 0u;

    while ( keepAlive() )
    {
        onLoop();
        ++frameIndex;

        if ( _splashScenePresented )
        {
            Console::printfn( LOCALE_STR( "LOG_KERNEL_SPLASH_REVEALED_AFTER_WARMUP_FRAMES" ), frameIndex );
            return;
        }

        if ( !keepAlive() ||
             _platformContext.app().ShutdownRequested() ||
             _platformContext.app().RestartRequested() )
        {
            break;
        }

        if ( Time::App::ElapsedMicroseconds() - startUS >= timeoutUS )
        {
            _splashRevealTimedOut = true;
            revealMainWindowAfterHandoff();
            Console::warnfn( LOCALE_STR( "WARN_KERNEL_SPLASH_REVEAL_TIMED_OUT_AFTER_FRAMES" ), frameIndex );
            return;
        }
    }
}

// The startup scene loads on a loader thread. Until it is ready the main thread keeps pumping window events, flushes the
// main-thread task completions the loader waits on, and presents the splash, so the OS never sees an unresponsive window.
ErrorCode Kernel::loadStartupSceneBehindSplash()
{
    const D64 loadStartUS = Time::App::ElapsedMicroseconds();
    D64 lastPresentUS = loadStartUS;
    U32 presentedFrames = 0u;
    bool cancelRequested = false;

    Project::SceneLoadPoll poll = Attorney::ProjectManagerKernel::pollSceneLoad( _projectManager.get() );
    while ( poll == Project::SceneLoadPoll::RUNNING )
    {
        if ( !cancelRequested && ( _platformContext.app().ShutdownRequested() || _platformContext.app().RestartRequested() ) )
        {
            cancelRequested = true;
            Attorney::ProjectManagerKernel::cancelSceneLoad( _projectManager.get() );
        }

        const D64 frameStartUS = Time::App::ElapsedMicroseconds();
        if ( presentLoadingFrame() )
        {
            const D64 nowUS = Time::App::ElapsedMicroseconds();
            RenderSmokeTest::RecordSceneLoadPresent( to_U64( nowUS - lastPresentUS ) );
            lastPresentUS = nowUS;
            ++presentedFrames;
        }

        const D64 frameMS = Time::MicrosecondsToMilliseconds( Time::App::ElapsedMicroseconds() - frameStartUS );
        if ( frameMS < to_D64( Config::Startup::LOADING_FRAME_TARGET_MS ) )
        {
            std::this_thread::sleep_for( std::chrono::milliseconds( to_U32( to_D64( Config::Startup::LOADING_FRAME_TARGET_MS ) - frameMS ) ) );
        }

        poll = Attorney::ProjectManagerKernel::pollSceneLoad( _projectManager.get() );
    }

    const D64 loadMS = Time::MicrosecondsToMilliseconds( Time::App::ElapsedMicroseconds() - loadStartUS );
    // The poll that ended the loop already applied the result, successful or not
    const bool success = poll == Project::SceneLoadPoll::ACTIVATED;
    RenderSmokeTest::ReportSceneLoad( to_U64( loadMS * 1000.0 ), success );
    Console::printfn( LOCALE_STR( "LOG_KERNEL_STARTUP_SCENE_AFTER_MS_LOADING_FRAMES" ),
                      success ? "loaded" : (cancelRequested ? "cancelled" : "failed"),
                      loadMS,
                      presentedFrames );

    // A load given up because the user closed the window is a clean exit: the caller sees the pending request and stops
    return (success || cancelRequested) ? ErrorCode::NO_ERR : ErrorCode::MISSING_SCENE_DATA;
}

// The one splash draw shared by startSplashScreen(), presentToScreen() warmup frames and loading frames
void Kernel::renderSplash( const vec2<U16>& drawableSize )
{
    const U64 elapsedAppTimeUS = to_U64( Time::App::ElapsedMicroseconds() - _splashStartUS );
    _splashScreen->render( _platformContext.gfx(),
                           drawableSize,
                           _platformContext.mainWindow().fullscreen(),
                           SplashBackgroundColour( _platformContext ),
                           elapsedAppTimeUS );
}

bool Kernel::presentLoadingFrame()
{
    PROFILE_SCOPE_AUTO( Profiler::Category::IO );

    SDLEventManager::pollEvents();
    // Completion callbacks of the loader's resource requests only run on the main thread
    PlatformContextIdleCall();

    bool presented = false;
    DisplayWindow& window = _platformContext.mainWindow();
    GFXDevice& gfx = _platformContext.gfx();
    // Without pictures there is no splash, but a long load still needs frames to delete resources and to free frame memory
    if ( !gfx.canRender() || (_splashScreen != nullptr && !window.minimized()) )
    {
        ResourceCache::OnFrameStart();
        const FrameEvent evt{};
        if ( gfx.frameStarted( evt ) )
        {
            if ( _splashScreen != nullptr )
            {
                renderSplash( window.getDrawableSize() );
            }
            presented = gfx.frameEnded( evt ) && gfx.lastFramePresented();
        }
        ResourceCache::OnFrameEnd();
        Memory::OnFrameEnd();
    }

    return presented;
}

void Kernel::onSplashPresented() noexcept
{
    if ( !_splashShown )
    {
        _splashShown = true;
        const U64 nowUS = to_U64( Time::App::ElapsedMicroseconds() );
        Warmup::GetCounters().splashShown( nowUS );
        Warmup::GetRevealGate().arm( nowUS );
    }
}

bool Attorney::KernelGFXDevice::AcceptIncompleteFrame( Kernel& kernel )
{
    Warmup::RevealGate& revealGate = Warmup::GetRevealGate();
    if ( revealGate.waived() )
    {
        return true;
    }

    revealGate.reopen();
    kernel._splashScenePresentationPending = false;
    kernel.renderSplash( kernel._platformContext.mainWindow().getDrawableSize() );
    return false;
}

void Kernel::onSplashScenePresented() noexcept
{
    _splashScenePresented = true;
    _splashScenePresentationPending = false;
    Warmup::GetRevealGate().release();
    revealMainWindowAfterHandoff();
    Warmup::GetCounters().splashRevealed( to_U64( Time::App::ElapsedMicroseconds() ) );
    _platformContext.sfx().setMusicPlaybackReady( true );

    if ( _splashRevealTimedOut && RenderSmokeTest::Enabled() && keepAlive() && _projectManager->loadComplete() )
    {
        _platformContext.gfx().queueMaterialDebugFlag( RenderSmokeTest::MaterialView() );
        RenderSmokeTest::MarkSceneReady();
    }
}

bool Kernel::splashRevealReady() const
{
    if ( !_projectManager->loadComplete() )
    {
        return false;
    }

    if ( _projectManager->activePlayerCount() == 0u )
    {
        return false;
    }

    if ( _platformContext.mainWindow().minimized() )
    {
        return false;
    }

    // A real scene draw (sky qualifies) was submitted in the display stage this frame.
    // Draw submission is a readiness proxy, not proof of visible pixels. The drawable-size
    // stability gate (in warmupSplashUntilSceneReady) confirms the window has settled, and
    // Warmup::RevealGate holds the reveal until shader and pipeline work has settled.
    return _renderPassManager->getLastTotalBinSize( RenderStage::DISPLAY ) > 0u;
}


ErrorCode Kernel::initialize(const string& entryPoint)
{
    const SysInfo& systemInfo = const_sysInfo();
    if (Config::REQUIRED_RAM_SIZE_IN_BYTES > systemInfo._availableRamInBytes)
    {
        return ErrorCode::NOT_ENOUGH_RAM;
    }

    g_printTimer = g_printTimerBase;

    Configuration& config = _platformContext.config();
    const ResourcePath userDirectory = RenderSmokeTest::Enabled() ? ResourcePath{} : Paths::g_userDataLocation;
    if ( !config.loadSettings( Paths::g_xmlDataLocation, userDirectory, entryPoint.c_str() ) )
    {
        Console::errorfn( LOCALE_STR( "ERROR_KERNEL_FAILED_LOAD_SETTINGS_FROM" ), entryPoint );
        return ErrorCode::PATHS_ERROR;
    }

    _userDataEnabled = !userDirectory.empty();
    config.applyRendererOverrides( _commandLine._flags );
    std::string startupError;
    if ( !_commandLine._startupValid )
    {
        Console::errorfn( LOCALE_STR( "ERROR_KERNEL_INVALID_STARTUP_ARGUMENTS" ), _commandLine._startupParseError );
        return ErrorCode::INVALID_STARTUP_ARGUMENTS;
    }
    StartupLaunch::Options startup = _commandLine._startup;

    if ( RenderSmokeTest::Enabled() )
    {
        std::string smokeWarning;
        if ( !StartupLaunch::ApplySmokeSelection( startup, RenderSmokeTest::Project(), RenderSmokeTest::Scene(), smokeWarning, startupError ) )
        {
            Console::errorfn( LOCALE_STR( "ERROR_KERNEL_INVALID_STARTUP_ARGUMENTS" ), startupError );
            return ErrorCode::INVALID_STARTUP_ARGUMENTS;
        }
        if ( !smokeWarning.empty() )
        {
            Console::warnfn( "{}", smokeWarning );
        }
    }

    const auto editorStartup = StartupLaunch::ResolveEditorStartup( startup._editor, Config::Build::IS_EDITOR_BUILD, Config::Build::ENABLE_EDITOR );
    if ( editorStartup == StartupLaunch::EditorStartup::UNAVAILABLE )
    {
        Console::errorfn( LOCALE_STR( "ERROR_KERNEL_ENABLEEDITOR_REQUESTED_BUT_THIS_BUILD_DOES" ) );
        return ErrorCode::INVALID_STARTUP_ARGUMENTS;
    }

    _openEditorAtStartup = editorStartup == StartupLaunch::EditorStartup::OPEN;
    if ( startup._project.has_value() )
    {
        Console::printfn( LOCALE_STR( "START_APPLICATION_PROJECT_ARGUMENT" ), *startup._project );
    }

    if ( RenderSmokeTest::Enabled() )
    {
        const RenderSmokeTest::Backend backend = RenderSmokeTest::SelectedBackend();
        const bool vulkan = backend == RenderSmokeTest::Backend::VULKAN;
        const bool pictures = backend != RenderSmokeTest::Backend::NONE;
        const bool perfMode = RenderSmokeTest::PerfModeRequested();
        if ( !Config::Build::IS_EDITOR_BUILD || ( vulkan && !perfMode && !Config::ENABLE_GPU_VALIDATION ) ||
             startup._editor == StartupLaunch::EditorOverride::DISABLE ||
             _commandLine._flags._disableRenderAPIDebugging )
        {
            Console::errorfn( LOCALE_STR( "ERROR_KERNEL_RENDER_SMOKE_TEST_REQUIRES_EDITOR_BUILD" ) );
            return ErrorCode::RENDER_SMOKE_TEST_FAILED;
        }

        // Apply the smoke backend override in memory only.
        config.runtime.targetRenderingAPI = to_U8( vulkan ? RenderAPI::Vulkan : pictures ? RenderAPI::OpenGL : RenderAPI::None );
        // Perf mode measures renderer cost without validation layers / GL debug output; the smoke options pin each
        // validation feature independently of Config/Config.xml.
        config.debug.renderer.enableRenderAPIDebugging = pictures && !perfMode;
        config.debug.renderer.enableRenderAPIBestPractices = RenderSmokeTest::APIBestPracticesRequested();
        config.debug.renderer.enableRenderAPISyncValidation = RenderSmokeTest::APISyncValidationRequested();
        config.debug.renderer.enableSynchronousRenderAPIDebugging = RenderSmokeTest::APISyncDebugOutputRequested();
        config.audio.enableMusic = RenderSmokeTest::MusicRequested();
        if ( const U8 msaaSamples = RenderSmokeTest::RequestedMSAASamples(); msaaSamples != RenderSmokeTest::MSAA_SAMPLES_FROM_CONFIG )
        {
            config.rendering.MSAASamples = msaaSamples;
        }
        if ( const U8 quality = RenderSmokeTest::RequestedParallaxQuality(); quality != RenderSmokeTest::PARALLAX_QUALITY_FROM_CONFIG )
        {
            config.rendering.parallax.quality = quality;
        }
        if ( const U8 logicalCores = RenderSmokeTest::RequestedLogicalCores(); logicalCores != 0u && !Runtime::limitLogicalCores( logicalCores ) )
        {
            Console::errorfn( LOCALE_STR( "ERROR_KERNEL_RENDER_SMOKE_TEST_COULD_NOT_LIMIT" ), logicalCores );
            return ErrorCode::RENDER_SMOKE_TEST_FAILED;
        }
    }

#if DVD_ALLOCATION_TRACKING
    Memory::SetRuntimeAllocationTrackingEnabled( config.debug.enableAllocationTracking || RenderSmokeTest::MidFrameAllocsActive() );
#endif

    if (config.runtime.targetRenderingAPI >= to_U8(RenderAPI::COUNT))
    {
        config.runtime.targetRenderingAPI = to_U8(RenderAPI::OpenGL);
    }

    const U32 totalWorkerCount = config.runtime.maxWorkerThreads > 0
        ? to_U32( config.runtime.maxWorkerThreads )
        : Runtime::logicalCoreCount();
    const I16 requestedAssetWorkers = config.runtime.assetLoaderThreads;
    const U32 assetWorkerCount = requestedAssetWorkers > 0 ? to_U32( requestedAssetWorkers ) : 0u;
    // Debug builds keep the runtime count during loads: the Debug CRT heap serialises the extra workers and loads get slower
    g_threadPoolSizes = ThreadPoolSizing::Calculate( totalWorkerCount, assetWorkerCount, !Config::Build::IS_DEBUG_BUILD );

    if ( requestedAssetWorkers < 0 )
    {
        Console::warnfn( LOCALE_STR( "INVALID_ASSET_LOADER_THREADS" ), requestedAssetWorkers );
    }
    else if ( assetWorkerCount != 0u && assetWorkerCount != g_threadPoolSizes._asset )
    {
        Console::warnfn( LOCALE_STR( "LIMIT_ASSET_LOADER_THREADS" ),
                         assetWorkerCount, g_threadPoolSizes._asset );
    }
    Console::printfn( LOCALE_STR( "TASK_POOL_SIZES" ),
                     g_threadPoolSizes._asset, g_threadPoolSizes._assetLoad, g_threadPoolSizes._render,
                     g_threadPoolSizes._highPriority, g_threadPoolSizes._lowPriority );

    _platformContext.pfx().apiID(PXDevice::PhysicsAPI::Jolt);
    _platformContext.sfx().apiID(SFXDevice::AudioAPI::SDL);

    Console::printfn( LOCALE_STR( "START_APPLICATION_WORKING_DIRECTORY" ) , systemInfo._workingDirectory.string() );

    Console::printfn( LOCALE_STR( "START_NETWORK_INTERFACE" ) ) ;

    ErrorCode initError = _platformContext.networking().init(config.serverAddress, config.allowRemoteConnections);

    if (initError != ErrorCode::NO_ERR)
    {
        return initError;
    }

    DIVIDE_UNUSED( Locale::ChangeLanguage( config.language.c_str() ) );

    Console::printfn(LOCALE_STR("START_RENDER_INTERFACE"));

    const RenderAPI renderingAPI = static_cast<RenderAPI>(config.runtime.targetRenderingAPI);

    initError = Attorney::ApplicationKernel::SetRenderingAPI(_platformContext.app(), renderingAPI);

    if (initError != ErrorCode::NO_ERR)
    {
        return initError;
    }

    ResourceCache::Init(renderingAPI, _platformContext);
    Attorney::TextureKernel::UseTextureDDSCache( config.debug.cache.enabled && config.debug.cache.textureDDS );

    if ( RenderSmokeTest::Enabled() )
    {
        RenderSmokeTest::ConfigureMaterialView();
    }
    Camera::InitPool();
    initError = _platformContext.gfx().initRenderingAPI(_commandLine._argc, _commandLine._argv, renderingAPI);

    if (initError != ErrorCode::NO_ERR)
    {
        return initError;
    }

    { // Start thread pools
        std::atomic_size_t threadCounter = TotalThreadCount(TaskPoolType::COUNT);

        for ( U8 i = 0u; i < to_base(TaskPoolType::COUNT); ++i)
        {
            const TaskPoolType poolType = static_cast<TaskPoolType>(i);
             if (!_platformContext.taskPool( poolType ).init(
                TotalThreadCount( poolType ),
                [&threadCounter, poolType, &ctx = _platformContext](const size_t threadIndex, const std::thread::id& threadID)
                {
                    Attorney::PlatformContextKernel::onThreadCreated( ctx, poolType, threadIndex, threadID);
                    threadCounter.fetch_sub(1);
                }))
            {
                return ErrorCode::CPU_NOT_SUPPORTED;
            }
        }

        WAIT_FOR_CONDITION(threadCounter.load() == 0);

        _platformContext.beginAssetLoad();
        _startupAssetLoad = true;
    }

    initError = _platformContext.gfx().postInitRenderingAPI(config.runtime.resolution);
    if (initError != ErrorCode::NO_ERR)
    {
        return initError;
    }

    SceneEnvironmentProbePool::OnStartup(_platformContext.gfx());

    _inputConsumers.resize(0);
    if constexpr(Config::Build::ENABLE_EDITOR)
    {
        _inputConsumers.emplace_back(&_platformContext.editor(), InputConsumerType::Editor);
    }

    _inputConsumers.emplace_back(&_platformContext.gui(), InputConsumerType::GUI);
    _inputConsumers.emplace_back(_projectManager.get(), InputConsumerType::Scene);
    _recordingHotkey = Input::DefaultRecordingHotkey();

    // Add our needed app-wide render passes. RenderPassManager is responsible for deleting these!
    // Shadow maps only need to be submitted first: stages record in parallel with SHADOW and LightPool patches shadow indices afterwards.
    // DISPLAY/NODE_PREVIEW only wait until REFLECTION/REFRACTION have assigned the reflector/refractor textures they sample.
    // The reflection and refraction views themselves record in parallel with them.
    _renderPassManager->setRenderPass(RenderStage::SHADOW,       {   });
    _renderPassManager->setRenderPass(RenderStage::REFLECTION,   { RenderStage::SHADOW });
    _renderPassManager->setRenderPass(RenderStage::REFRACTION,   { RenderStage::SHADOW });
    _renderPassManager->setRenderPass(RenderStage::DISPLAY,      { RenderStage::REFLECTION, RenderStage::REFRACTION }, { RenderStage::REFLECTION, RenderStage::REFRACTION });
    _renderPassManager->setRenderPass(RenderStage::NODE_PREVIEW, { RenderStage::REFLECTION, RenderStage::REFRACTION }, { RenderStage::REFLECTION, RenderStage::REFRACTION });

    Console::printfn(LOCALE_STR("SCENE_ADD_DEFAULT_CAMERA"));

    WindowManager& winManager = _platformContext.app().windowManager();
    winManager.mainWindow()->addEventListener(WindowEvent::LOST_FOCUS,
    {
        ._cbk = [this]( const DisplayWindow::WindowEventArgs& )
        {
            if constexpr ( Config::Build::ENABLE_EDITOR )
            {
                _platformContext.editor().onWindowFocusLost();
            }
            _projectManager->onChangeFocus( false );
            return true;
        },
        ._name = "Kernel::LOST_FOCUS"
    });

    winManager.mainWindow()->addEventListener(WindowEvent::GAINED_FOCUS,
    {
        ._cbk = [mgr = _projectManager.get()](const DisplayWindow::WindowEventArgs& )
        {
            mgr->onChangeFocus(true);
            return true;
        },
        ._name = "Kernel::GAINED_FOCUS"
    });

    Script::OnStartup();
    ProjectManager::OnStartup(_platformContext);
    initError = _platformContext.gui().init(_platformContext);
    if ( initError != ErrorCode::NO_ERR )
    {
        return initError;
    }

    if ( _platformContext.gfx().canRender() )
    {
        startSplashScreen();
    }
    else if ( _openEditorAtStartup )
    {
        // Edit mode pauses the simulation, and nobody could see the editor to leave it
        Console::printfn( LOCALE_STR( "EDITOR_CLOSED_WITHOUT_RENDERING" ) );
        _openEditorAtStartup = false;
    }

    Console::printfn(LOCALE_STR("START_SOUND_INTERFACE"));
    initError = _platformContext.sfx().initAudioAPI();
    if (initError != ErrorCode::NO_ERR)
    {
        return initError;
    }

    if constexpr (Config::Build::ENABLE_EDITOR)
    {
        _platformContext.editor().prepareSimulation( _openEditorAtStartup );
    }

    Console::printfn(LOCALE_STR("START_PHYSICS_INTERFACE"));
    initError = _platformContext.pfx().initPhysicsAPI(config.runtime.simSpeed);
    if (initError != ErrorCode::NO_ERR)
    {
        return initError;
    }

    ProjectIDs& projects = Attorney::ProjectManagerKernel::init(_projectManager.get());
    if ( projects.empty() )
    {
        Console::errorfn( LOCALE_STR( "ERROR_PROJECTS_LOAD" ) );
        return ErrorCode::MISSING_PROJECT_DATA;
    }

    ProjectID targetProject{};
    {
        std::vector<std::string_view> projectNames;
        projectNames.reserve( projects.size() );
        for ( const ProjectID& project : projects )
        {
            projectNames.emplace_back( project._name.c_str(), project._name.size() );
        }

        const auto choice = StartupLaunch::ChooseProject( startup._project, projectNames, config );
        if ( !choice._index.has_value() )
        {
            Console::errorfn( LOCALE_STR( "ERROR_KERNEL_STARTUP_PROJECT_SELECTION_FAILED" ), choice._error );
            return ErrorCode::MISSING_PROJECT_DATA;
        }

        targetProject = projects[*choice._index];
    }

    Console::printfn( LOCALE_STR( "START_FRAMEWORK_GAME" ), targetProject._name.c_str() );

    Attorney::ProjectManagerKernel::SetOpenEditorAtStartup( _projectManager.get(), _openEditorAtStartup );
    initError = Attorney::ProjectManagerKernel::loadStartupProject( _projectManager.get(), targetProject, startup._scene );

    if ( initError == ErrorCode::NO_ERR )
    {
        initError = loadStartupSceneBehindSplash();
    }

    if ( initError != ErrorCode::NO_ERR )
    {
        return initError;
    }

    if ( !_projectManager->loadComplete() &&
         ( _platformContext.app().ShutdownRequested() || _platformContext.app().RestartRequested() ) )
    {
        return ErrorCode::NO_ERR;
    }

    idle(true, 0u, 0u);

    if (!_projectManager->loadComplete())
    {
        Console::errorfn(LOCALE_STR("ERROR_SCENE_LOAD_NOT_CALLED"), targetProject._name.c_str() );
        return ErrorCode::MISSING_SCENE_LOAD_CALL;
    }

#if ENABLE_FUNCTION_PROFILING || DVD_ALLOCATION_TRACKING
    _platformContext.gui().addText("ProfileData",                // Unique ID
                                    RelativePosition2D{
                                         ._x = RelativeValue{
                                             ._scale = 0.75f, 
                                             ._offset = 0.0f
                                         },
                                         ._y = RelativeValue{
                                             ._scale = 0.2f,
                                             ._offset = 0.0f
                                         }
                                    },                           // Position
                                    Font::DROID_SERIF_BOLD,      // Font
                                    UColour4(255,  50, 0, 255),  // Colour
                                    "",                          // Text
                                    true,                        // Multiline
                                    12);                         // Font size
#endif //ENABLE_FUNCTION_PROFILING

    ShadowMap::initShadowMaps(_platformContext.gfx());

    _renderPassManager->postInit();

    if constexpr (Config::Build::ENABLE_EDITOR) 
    {
        if (!_platformContext.editor().init(config.runtime.resolution)) 
        {
            return ErrorCode::EDITOR_INIT_ERROR;
        }
        _projectManager->addSelectionCallback([ctx = &_platformContext](const PlayerIndex idx, const vector<SceneGraphNode*>& nodes)
        {
            ctx->editor().selectionChangeCallback(idx, nodes);
        });

        if (!config.runtime.enableEditor)
        {
            _platformContext.editor().toggle(false);
        }

    }

    Console::printfn(LOCALE_STR("INITIAL_DATA_LOADED"));

    return initError;
}

void Kernel::shutdown()
{
    Console::printfn(LOCALE_STR("STOP_KERNEL"));

    if ( _inputRecorder.isRecording() )
    {
        Console::warnfn( LOCALE_STR( "WARN_KERNEL_INPUT_RECORDING_ENDS_AT_SHUTDOWN" ) );
        finishInputRecording( nullptr );
    }

    if ( userDataEnabled() )
    {
        _platformContext.config().save();
    }

    // Background cache conversions can take minutes; abandon them instead of draining the pools behind them.
    ImageTools::DDSCache::CancelWrites();
    for (U8 i = 0u; i < to_U8(TaskPoolType::COUNT); ++i)
    {
        _platformContext.taskPool( static_cast<TaskPoolType>(i)).waitForAllTasks(true);
    }
    
    if constexpr (Config::Build::ENABLE_EDITOR)
    {
        if ( _platformContext.editor().inEditMode() )
        {
            _platformContext.sfx().stopMusic();
        }
        _platformContext.editor().toggle(false);
    }

    Warmup::GetRevealGate().release();
    ProjectManager::OnShutdown(_platformContext);
    Script::OnShutdown();
    _projectManager.reset();

    ShadowMap::destroyShadowMaps(_platformContext.gfx());
    _renderPassManager.reset();

    SceneEnvironmentProbePool::OnShutdown(_platformContext.gfx());
    // A failed startup returns before stopSplashScreen(); release its texture while the resource cache is alive.
    _splashPresenting = false;
    _splashScreen.reset();
    ResourceCache::Stop();

    // Join workers before destroying GFX. Leaving pools running through terminate()
    // keeps render/asset threads live against a torn-down device.
    for (U8 i = 0u; i < to_U8(TaskPoolType::COUNT); ++i)
    {
        _platformContext.taskPool( static_cast<TaskPoolType>(i) ).waitForAllTasks( true );
    }

    const auto logShutdownPhase = []( const char* name, const D64 startMs )
    {
        if ( RenderSmokeTest::Enabled() )
        {
            Console::printfn( LOCALE_STR( "LOG_KERNEL_SHUTDOWN_TOOK_MS" ),
                              name,
                              Time::App::ElapsedMilliseconds() - startMs );
        }
    };

    const D64 joinStartMs = Time::App::ElapsedMilliseconds();
    for ( U8 i = 0u; i < to_U8( TaskPoolType::COUNT ); ++i )
    {
        const D64 poolStartMs = Time::App::ElapsedMilliseconds();
        _platformContext.taskPool( static_cast<TaskPoolType>(i) ).shutdown();
        if ( RenderSmokeTest::Enabled() )
        {
            Console::printfn( LOCALE_STR( "LOG_KERNEL_SHUTDOWN_TASK_POOL_JOINED_MS" ),
                              to_U32( i ),
                              Time::App::ElapsedMilliseconds() - poolStartMs );
        }
    }
    logShutdownPhase( "all task pools", joinStartMs );

    // Report leaks while the resource cache and GFX names are still valid. Doing
    // this after terminate() left a multi-minute silent gap before STOP_ENGINE_OK.
    const D64 leakStartMs = Time::App::ElapsedMilliseconds();
    ResourceCache::PrintLeakedResources();
    logShutdownPhase( "PrintLeakedResources", leakStartMs );

    _platformContext.componentMask( to_base( PlatformContext::SystemComponentType::NONE ) );

    const D64 terminateStartMs = Time::App::ElapsedMilliseconds();
    _platformContext.terminate();
    logShutdownPhase( "platform terminate", terminateStartMs );

    CameraAnimator::Reset();
    Camera::DestroyPool();

    const D64 memoryStartMs = Time::App::ElapsedMilliseconds();
    Memory::Shutdown();
    logShutdownPhase( "Memory::Shutdown", memoryStartMs );

    Console::printfn(LOCALE_STR("STOP_ENGINE_OK"));
}

bool Kernel::onWindowSizeChange(const SizeChangeParams & params)
{
    Attorney::GFXDeviceKernel::onWindowSizeChange(_platformContext.gfx(), params);

    if constexpr (Config::Build::ENABLE_EDITOR)
    {
        _platformContext.editor().onWindowSizeChange(params);
    }

    return true;
}

bool Kernel::onResolutionChange(const SizeChangeParams& params)
{
    _projectManager->onResolutionChange(params);

    Attorney::GFXDeviceKernel::onResolutionChange(_platformContext.gfx(), params);

    if (!_splashScreenUpdating)
    {
        _platformContext.gui().onResolutionChange(params);
    }

    if constexpr(Config::Build::ENABLE_EDITOR)
    {
        _platformContext.editor().onResolutionChange(params);
    }

    return true;
}

#pragma region Input Management

bool Kernel::onKeyInternal( Input::KeyEvent& argInOut )
{
    if ( !_deliveringScriptedInput )
    {
        if constexpr ( Config::Build::ENABLE_EDITOR )
        {
            if ( handleRecordingHotkey( argInOut ) )
            {
                return true;
            }
        }
        // The gate may deliver presses of its own; they must not pass through it again
        _deliveringScriptedInput = true;
        const bool admitted = _deviceInputGate.admitKey( argInOut, _inputPlayer.isRunning(), *this, &_platformContext.mainWindow() );
        _deliveringScriptedInput = false;
        if ( !admitted )
        {
            return true;
        }
    }
    _inputRecorder.observeKey( argInOut, _simulationTick );
    stopFullInputRecording();

    if constexpr ( Config::Build::ENABLE_EDITOR )
    {
        Editor& editor = _platformContext.editor();
        editor.trackKey( argInOut );
        // A closed editor takes no input, but the release of a key it consumed before closing is still its own
        if ( !editor.processInput() && editor.routeKeyWhileClosed( argInOut ) )
        {
            return true;
        }
    }

    for (auto& inputConsumer : _inputConsumers)
    {
        if ( _inputConsumerLock.isLockedOut( inputConsumer._type ) )
        {
            if ( inputConsumer._ptr->processInput() && inputConsumer._ptr->onLockedOutKey( argInOut ) )
            {
                return true;
            }
            continue;
        }

        if (inputConsumer._ptr->processInput() && inputConsumer._ptr->onKey(argInOut))
        {
            return true;
        }
    }

    return false;
}

void Kernel::convertMousePosition( Input::MouseEvent& eventInOut ) const noexcept
{
    if constexpr ( Config::Build::ENABLE_EDITOR )
    {
        if ( _platformContext.editor().processInput() )
        {
            return;
        }
    }

    const DisplayWindow& window = _platformContext.mainWindow();
    if ( eventInOut._sourceWindow != &window )
    {
        return;
    }

    const int2 position{ eventInOut.state().X.abs, eventInOut.state().Y.abs };
    const int2 converted = WindowToRenderPosition( position,                                        //position
                                                   window.getDimensions(),                          //window
                                                   window.getDrawableSize(),                        //drawable
                                                   _platformContext.gfx().renderingResolution() );  //render
    Input::Attorney::MouseEventConsumer::setAbsolutePosition( eventInOut, converted );
}

bool Kernel::onMouseMovedInternal( Input::MouseMoveEvent& argInOut )
{
    if ( !_deliveringScriptedInput && !_deviceInputGate.admitMouseMove( argInOut, _inputPlayer.isRunning() ) )
    {
        return true;
    }
    _inputRecorder.observeMouseMove( argInOut, _simulationTick, argInOut._sourceWindow == &_platformContext.mainWindow() );
    stopFullInputRecording();

    if ( !argInOut._wheelEvent )
    {
        convertMousePosition( argInOut );
    }

    for (auto& inputConsumer : _inputConsumers)
    {
        if ( _inputConsumerLock.isLockedOut( inputConsumer._type ) )
        {
            if ( inputConsumer._ptr->processInput() )
            {
                inputConsumer._ptr->onLockedOutMouseMoved( argInOut );
            }
            continue;
        }

        if (inputConsumer._ptr->processInput() && inputConsumer._ptr->onMouseMoved(argInOut))
        {
            return true;
        }
    }

    return false;
}

bool Kernel::onMouseButtonInternal( Input::MouseButtonEvent& argInOut )
{
    if ( !_deliveringScriptedInput )
    {
        _deliveringScriptedInput = true;
        const bool admitted = _deviceInputGate.admitMouseButton( argInOut, _inputPlayer.isRunning(), *this, &_platformContext.mainWindow() );
        _deliveringScriptedInput = false;
        if ( !admitted )
        {
            return true;
        }
    }
    _inputRecorder.observeMouseButton( argInOut, _simulationTick, argInOut._sourceWindow == &_platformContext.mainWindow() );
    stopFullInputRecording();

    convertMousePosition( argInOut );

    for (auto& inputConsumer : _inputConsumers)
    {
        const bool locked = _inputConsumerLock.isLockedOut( inputConsumer._type );
        if constexpr ( Config::Build::ENABLE_EDITOR )
        {
            if ( inputConsumer._type == InputConsumerType::Editor && _platformContext.editor().routeIsolatedMouseButton( argInOut, locked ) )
            {
                return true;
            }
        }
        if ( locked )
        {
            if ( inputConsumer._ptr->processInput() )
            {
                inputConsumer._ptr->onLockedOutMouseButton( argInOut );
            }
            continue;
        }

        if (inputConsumer._ptr->processInput() && inputConsumer._ptr->onMouseButton(argInOut))
        {
            return true;
        }
    }

    return false;
}

bool Kernel::onJoystickButtonInternal(Input::JoystickEvent& argInOut)
{
    if ( !admitsJoystick( argInOut ) )
    {
        return true;
    }
    _inputRecorder.observeUnsupported();

    for (auto& inputConsumer : _inputConsumers)
    {
        if (acceptsInput( inputConsumer ) && inputConsumer._ptr->onJoystickButton(argInOut))
        {
            return true;
        }
    }

    return false;
}

bool Kernel::onJoystickAxisMovedInternal(Input::JoystickEvent& argInOut)
{
    if ( !admitsJoystick( argInOut ) )
    {
        return true;
    }
    _inputRecorder.observeUnsupported();

    for (auto& inputConsumer : _inputConsumers)
    {
        if (acceptsInput( inputConsumer ) && inputConsumer._ptr->onJoystickAxisMoved(argInOut))
        {
            return true;
        }
    }

    return false;
}

bool Kernel::onJoystickPovMovedInternal(Input::JoystickEvent& argInOut)
{
    if ( !admitsJoystick( argInOut ) )
    {
        return true;
    }
    _inputRecorder.observeUnsupported();

    for (auto& inputConsumer : _inputConsumers)
    {
        if (acceptsInput( inputConsumer ) && inputConsumer._ptr->onJoystickPovMoved(argInOut))
        {
            return true;
        }
    }

    return false;
}

bool Kernel::onJoystickBallMovedInternal(Input::JoystickEvent& argInOut)
{
    if ( !admitsJoystick( argInOut ) )
    {
        return true;
    }
    _inputRecorder.observeUnsupported();

    for (auto& inputConsumer : _inputConsumers)
    {
        if (acceptsInput( inputConsumer ) && inputConsumer._ptr->onJoystickBallMoved(argInOut))
        {
            return true;
        }
    }

    return false;
}

bool Kernel::onJoystickRemapInternal(Input::JoystickEvent& argInOut)
{
    if ( !admitsJoystick( argInOut ) )
    {
        return true;
    }
    _inputRecorder.observeUnsupported();

    for (auto& inputConsumer : _inputConsumers)
    {
        if (acceptsInput( inputConsumer ) && inputConsumer._ptr->onJoystickRemap(argInOut))
        {
            return true;
        }
    }

    return false;
}

bool Kernel::onTextInputInternal(Input::TextInputEvent& argInOut)
{
    if ( dropsDeviceInput() )
    {
        return true;
    }
    _inputRecorder.observeUnsupported();

    for (auto& inputConsumer : _inputConsumers)
    {
        if (acceptsInput( inputConsumer ) && inputConsumer._ptr->onTextInput(argInOut))
        {
            return true;
        }
    }

    return false;
}

bool Kernel::onTextEditInternal(Input::TextEditEvent& argInOut)
{
    if ( dropsDeviceInput() )
    {
        return true;
    }
    _inputRecorder.observeUnsupported();

    for (auto& inputConsumer : _inputConsumers)
    {
        if (acceptsInput( inputConsumer ) && inputConsumer._ptr->onTextEdit(argInOut))
        {
            return true;
        }
    }

    return false;
}

bool Kernel::onDeviceAddOrRemoveInternal(Input::InputEvent& argInOut)
{
    if ( argInOut._deviceType == Input::InputDeviceType::GAMEPAD && argInOut._eventType == Input::InputEventType::DEVICE_REMOVED )
    {
        _deviceInputGate.forgetGamepad( argInOut._deviceIndex );
    }

    for (auto& inputConsumer : _inputConsumers)
    {
        if (acceptsInput( inputConsumer ) && inputConsumer._ptr->onDeviceAddOrRemove(argInOut))
        {
            return true;
        }
    }

    return false;
}

bool Kernel::acceptsInput( const InputInterfacePair& consumer ) const noexcept
{
    return !_inputConsumerLock.isLockedOut( consumer._type ) && consumer._ptr->processInput();
}

void Kernel::lockInputToConsumer( const InputConsumerType type )
{
    _inputConsumerLock.lockTo( type );
}

void Kernel::unlockInputFromConsumer( const InputConsumerType type )
{
    _inputConsumerLock.unlockFrom( type );
}

bool Kernel::dropsDeviceInput() const noexcept
{
    return _inputPlayer.isRunning() && !_deliveringScriptedInput;
}

bool Kernel::admitsJoystick( const Input::JoystickEvent& event ) noexcept
{
    return _deliveringScriptedInput || _deviceInputGate.admitJoystick( event, _inputPlayer.isRunning() );
}

bool Kernel::handleRecordingHotkey( const Input::KeyEvent& event )
{
    if ( event._key != _recordingHotkey._key || event._key == Input::KeyCode::KC_UNASSIGNED )
    {
        return false;
    }
    if ( _recordingHotkeyHeld )
    {
        _recordingHotkeyHeld = event._state != Input::InputState::RELEASED;
        return true;
    }
    if ( !_recordingHotkey.matches( event ) )
    {
        return false;
    }

    _recordingHotkeyHeld = true;
    if ( _inputRecorder.isRecording() )
    {
        finishInputRecording( &_recordingHotkey );
    }
    else
    {
        startHotkeyRecording();
    }
    return true;
}

void Kernel::startHotkeyRecording()
{
    if ( !userDataEnabled() )
    {
        Console::warnfn( LOCALE_STR( "WARN_KERNEL_INPUT_RECORDING_NO_USER_DATA" ) );
        return;
    }

    const Scene* scene = _projectManager->activeProject() != nullptr ? _projectManager->activeProject()->getActiveScene() : nullptr;
    if ( scene == nullptr )
    {
        Console::warnfn( LOCALE_STR( "WARN_KERNEL_INPUT_RECORDING_NO_ACTIVE_SCENE" ) );
        return;
    }

    const ResourcePath directory = Scene::GetSceneDataPath( *scene, Paths::g_userDataLocation ) / "InputRecordings";
    const std::time_t now = std::time( nullptr );
    std::tm localTime{};
#if defined(IS_WINDOWS_BUILD)
    const bool hasLocalTime = localtime_s( &localTime, &now ) == 0;
#else
    const bool hasLocalTime = localtime_r( &now, &localTime ) != nullptr;
#endif
    std::array<char, 32> stamp{};
    if ( !hasLocalTime || std::strftime( stamp.data(), stamp.size(), "%Y%m%d-%H%M%S", &localTime ) == 0u )
    {
        Console::errorfn( LOCALE_STR( "ERROR_KERNEL_INPUT_RECORDING_NO_LOCAL_TIME" ) );
        return;
    }

    constexpr U32 MAX_SUFFIX = Config::InputRecording::MAX_RECORDING_NAME_SUFFIX;
    string fileName = Util::StringFormat( "{}.inputscript", stamp.data() );
    for ( U32 suffix = 2u; fileExists( directory, fileName.c_str() ); ++suffix )
    {
        if ( suffix > MAX_SUFFIX )
        {
            Console::errorfn( LOCALE_STR( "ERROR_KERNEL_INPUT_RECORDING_TOO_MANY_WITH_NAME" ), directory, MAX_SUFFIX, stamp.data() );
            return;
        }
        fileName = Util::StringFormat( "{}-{}.inputscript", stamp.data(), suffix );
    }

    if ( !beginInputRecording( directory, fileName, true, &_recordingHotkey ) )
    {
        Console::warnfn( LOCALE_STR( "WARN_KERNEL_INPUT_RECORDING_BUSY" ) );
    }
}

bool Kernel::startInputRecording( const ResourcePath& targetPath, const std::string_view fileName, const bool midSession )
{
    return beginInputRecording( targetPath, fileName, midSession, nullptr );
}

bool Kernel::stopInputRecording()
{
    return finishInputRecording( nullptr );
}

bool Kernel::beginInputRecording( const ResourcePath& targetPath, const std::string_view fileName, const bool midSession, const Input::RecordingHotkey* hotkey )
{
    if ( _inputRecorder.isRecording() || _inputPlayer.isRunning() )
    {
        return false;
    }

    const vec2<U16> windowSize = _platformContext.mainWindow().getDimensions();
    Input::InputRecorder::StartParams params{};
    params._tick = _simulationTick;
    params._hotkey = hotkey;
    params._swallowed = &_deviceInputGate.swallowed();
    params._windowWidth = windowSize.width;
    params._windowHeight = windowSize.height;
    params._midSession = midSession;
    if ( !_inputRecorder.start( params ) )
    {
        return false;
    }

    _inputRecordingPath = targetPath;
    _inputRecordingFile = string{ fileName };
    Console::printfn( LOCALE_STR( "LOG_KERNEL_INPUT_RECORDING_STARTED" ), _simulationTick, windowSize.width, windowSize.height );
    return true;
}

bool Kernel::finishInputRecording( const Input::RecordingHotkey* hotkey )
{
    Input::InputScript script{};
    Input::InputRecordingStats stats{};
    if ( !_inputRecorder.stop( _simulationTick, hotkey, script, stats ) )
    {
        return false;
    }

    if ( stats._stoppedEarly )
    {
        Console::warnfn( LOCALE_STR( "WARN_KERNEL_INPUT_RECORDING_BUFFER_FULL" ), Config::InputRecording::MAX_EVENTS );
    }
    if ( stats._skippedEvents > 0u )
    {
        Console::warnfn( LOCALE_STR( "WARN_KERNEL_INPUT_RECORDING_SKIPPED_EVENTS" ), stats._skippedEvents );
    }

    std::string error;
    if ( !Input::SaveInputScript( script, _inputRecordingPath, _inputRecordingFile.c_str(), error ) )
    {
        Console::errorfn( LOCALE_STR( "ERROR_KERNEL_INPUT_RECORDING_NOT_SAVED" ), _inputRecordingPath, _inputRecordingFile, error );
        return false;
    }

    Console::printfn( LOCALE_STR( "LOG_KERNEL_INPUT_RECORDING_SAVED" ), _inputRecordingPath, _inputRecordingFile, stats._eventCount, script._durationTicks );
    return true;
}

void Kernel::stopFullInputRecording()
{
    if ( _inputRecorder.isFull() )
    {
        finishInputRecording( nullptr );
    }
}

Input::InputPlaybackError Kernel::startInputPlayback( Input::InputScript script )
{
    if ( _inputRecorder.isRecording() )
    {
        return Input::InputPlaybackError::BUSY;
    }

    const vec2<U16> windowSize = _platformContext.mainWindow().getDimensions();
    const Input::InputPlaybackError error = _inputPlayer.start( MOV( script ), _simulationTick, windowSize.width, windowSize.height );
    if ( error == Input::InputPlaybackError::NONE )
    {
        Console::printfn( LOCALE_STR( "LOG_KERNEL_INPUT_PLAYBACK_STARTED" ), _simulationTick, _inputPlayer.script()._ops.size(), _inputPlayer.script()._durationTicks );

        const bool wasDelivering = std::exchange( _deliveringScriptedInput, true );
        _deviceInputGate.releaseHeld( *this, &_platformContext.mainWindow() );
        _deliveringScriptedInput = wasDelivering;
    }
    return error;
}

void Kernel::stopInputPlayback()
{
    if ( !_inputPlayer.isRunning() )
    {
        return;
    }

    // May run from a callback of an event the player is delivering
    const bool wasDelivering = std::exchange( _deliveringScriptedInput, true );
    _inputPlayer.stop( *this, &_platformContext.mainWindow() );
    _deliveringScriptedInput = wasDelivering;
    Console::printfn( LOCALE_STR( "LOG_KERNEL_INPUT_PLAYBACK_STOPPED" ), _simulationTick );
}

void Kernel::updateInputPlayback()
{
    if ( !_inputPlayer.isRunning() )
    {
        return;
    }

    const bool wasDelivering = std::exchange( _deliveringScriptedInput, true );
    _inputPlayer.update( _simulationTick, *this, &_platformContext.mainWindow() );
    _deliveringScriptedInput = wasDelivering;

    if ( _inputPlayer.state() == Input::InputPlaybackState::FINISHED )
    {
        Console::printfn( LOCALE_STR( "LOG_KERNEL_INPUT_PLAYBACK_FINISHED" ), _simulationTick );
    }
}

#pragma endregion
};
