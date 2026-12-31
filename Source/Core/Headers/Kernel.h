/*
   Copyright (c) 2018-2026 DIVIDE-Studio
   Copyright (c) 2009-2026 Ionut Cava

   This file is part of DIVIDE Framework.

   Permission is hereby granted, free of charge, to any person obtaining a copy
   of this software
   and associated documentation files (the "Software"), to deal in the Software
   without restriction,
   including without limitation the rights to use, copy, modify, merge, publish,
   distribute, sublicense,
   and/or sell copies of the Software, and to permit persons to whom the
   Software is furnished to do so,
   subject to the following conditions:

   The above copyright notice and this permission notice shall be included in
   all copies or substantial portions of the Software.

   THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
   IMPLIED,
   INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY, FITNESS FOR A
   PARTICULAR PURPOSE AND NONINFRINGEMENT.
   IN NO EVENT SHALL THE AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM,
   DAMAGES OR OTHER LIABILITY,
   WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM, OUT OF OR
   IN CONNECTION WITH THE SOFTWARE
   OR THE USE OR OTHER DEALINGS IN THE SOFTWARE.

 */

#pragma once
#ifndef DVD_CORE_KERNEL_H_
#define DVD_CORE_KERNEL_H_

#include "PlatformContext.h"
#include "EngineCommandLine.h"
#include "LoopTimingData.h"
#include "Core/Time/Headers/MainThreadTimings.h"
#include "Managers/Headers/FrameListenerManager.h"
#include "InputConsumerLock.h"
#include "InputRecording.h"
#include "Platform/Input/Headers/InputAggregatorInterface.h"

namespace Divide {

class Scene;
class Editor;
class PXDevice;
class GFXDevice;
class SFXDevice;
class GUISplash;
class Application;
class ProjectManager;
class PlatformContext;
class SceneRenderState;
class RenderPassManager;

namespace Input
{
    struct MouseState;
    class InputInterface;
};

enum class RenderStage : U8;

struct FrameEvent;
struct DebugInterface;
struct SizeChangeParams;

namespace Attorney {
    class KernelApplication;
    class KernelWindowManager;
    class KernelDebugInterface;
    class KernelGFXDevice;
    class KernelTestAccess;
};

namespace Time {
    class ProfileTimer;
};

/// Frame diagnostics for non-shipping builds, refreshed a few times per second. The editor draws them in its menu bar.
struct FrameStatus
{
    /// "[Project / Scene] - [Build] - [Render API]"
    string _prefix;
    F32 _fps = 0.f;
    /// The last completed main loop's time, without the frame-rate cap's wait
    F32 _cpuTimeMS = 0.f;
    /// Last GPU frame time the render backend measured
    F32 _gpuTimeMS = 0.f;
    /// Interpolation factor between the last two simulation steps
    F32 _alpha = 0.f;
    U32 _runtimeSeconds = 0u;
    /// Simulation steps run by the last frame
    U8 _updateLoops = 0u;
};

/// The kernel is the main system that connects all of our various systems: windows, gfx, sfx, input, physics, timing, etc
class Kernel final : public Input::InputAggregatorInterface,
                     NonCopyable
{
    friend class Attorney::KernelApplication;
    friend class Attorney::KernelWindowManager;
    friend class Attorney::KernelDebugInterface;
    friend class Attorney::KernelGFXDevice;
    friend class Attorney::KernelTestAccess;

    public:
        using InputConsumerType = Divide::InputConsumerType;

    public:

        Kernel(const EngineCommandLine& commandLine, Application& parentApp);
        ~Kernel() override;

        /// Our main application rendering loop: Call input requests, physics calculations, pre-rendering, rendering,post-rendering etc
        void onLoop();
        /// Called after a swap-buffer call and before a clear-buffer call.
        /// In a GPU-bound application, the CPU will wait on the GPU to finish processing the frame so this should keep it busy (old-GLUT heritage)
        void idle(bool fast, U64 deltaTimeUSGame, U64 deltaTimeUSApp );
    

        /// A windowed main window drops native decoration only while the editor draws its title band and custom chrome is available
        void applyMainWindowChrome(bool editorTitleBand);

        /// InputConsumerType::COUNT locks all input consumers
        void lockInputToConsumer(InputConsumerType type);
        /// InputConsumerType::COUNT unlocks all input consumers
        void unlockInputFromConsumer(InputConsumerType type);

        /// Index of the next fixed simulation tick. Input arriving now is first seen by this tick.
        [[nodiscard]] U64 simulationTick() const noexcept { return _simulationTick; }
        /// Records keyboard and mouse input from the next tick until stopInputRecording saves it to targetPath/fileName.
        /// False while recording or playing back.
        [[nodiscard]] bool startInputRecording( const ResourcePath& targetPath, std::string_view fileName, bool midSession );
        /// Saves the recording. False if nothing was recording or the file could not be written.
        bool stopInputRecording();
        [[nodiscard]] bool isRecordingInput() const noexcept { return _inputRecorder.isRecording(); }
        /// Plays the script from the next tick through the Kernel's input entry. Real keyboard, mouse, gamepad and text
        /// input is dropped until the script ends or stopInputPlayback is called.
        [[nodiscard]] Input::InputPlaybackError startInputPlayback( Input::InputScript script );
        /// Ends a running playback, releasing everything it holds
        void stopInputPlayback();
        [[nodiscard]] const Input::InputPlayer& inputPlayer() const noexcept { return _inputPlayer; }

        /// Pauses or resumes the simulation, through the editor while it is open
        void togglePause();

        PROPERTY_RW(LoopTimingData, timingData);
        PROPERTY_RW(bool, keepAlive, true);
        PROPERTY_RW(bool, paused, false); // By the pause key; an open editor keeps its own state
        /// Startup selects whether this session can read and write personal settings, saves and screenshots.
        PROPERTY_R( bool, userDataEnabled, false );
        PROPERTY_R(FrameStatus, frameStatus);
        PROPERTY_R(Time::MainThreadTimings, mainThreadTimings);
        PROPERTY_R(std::unique_ptr<ProjectManager>, projectManager);
        PROPERTY_R(std::unique_ptr<RenderPassManager>, renderPassManager);

        PROPERTY_R(FrameListenerManager, frameListenerMgr);
        PROPERTY_R(PlatformContext, platformContext);

        FORCE_INLINE FrameListenerManager& frameListenerMgr() noexcept { return _frameListenerMgr; }
        FORCE_INLINE PlatformContext& platformContext() noexcept { return _platformContext; }
        FORCE_INLINE Time::MainThreadTimings& mainThreadTimings() noexcept { return _mainThreadTimings; }

        /// Threads each pool creates. The asset-loader pool creates its load-time count; RuntimeAssetLoaderThreadCount() of them run outside loads.
        static size_t TotalThreadCount(TaskPoolType type) noexcept;
        static size_t RuntimeAssetLoaderThreadCount() noexcept;

    protected:
        [[nodiscard]] bool onKeyInternal(Input::KeyEvent& argInOut) override;
        [[nodiscard]] bool onMouseMovedInternal(Input::MouseMoveEvent& argInOut) override;
        [[nodiscard]] bool onMouseButtonInternal(Input::MouseButtonEvent& argInOut) override;
        [[nodiscard]] bool onJoystickButtonInternal(Input::JoystickEvent& argInOut) override;
        [[nodiscard]] bool onJoystickAxisMovedInternal(Input::JoystickEvent& argInOut) override;
        [[nodiscard]] bool onJoystickPovMovedInternal(Input::JoystickEvent& argInOut) override;
        [[nodiscard]] bool onJoystickBallMovedInternal(Input::JoystickEvent& argInOut) override;
        [[nodiscard]] bool onJoystickRemapInternal(Input::JoystickEvent& argInOut) override;
        [[nodiscard]] bool onTextInputInternal(Input::TextInputEvent& argInOut) override;
        [[nodiscard]] bool onTextEditInternal(Input::TextEditEvent& argInOut) override;
        [[nodiscard]] bool onDeviceAddOrRemoveInternal(Input::InputEvent& argInOut) override;

     private:
        ErrorCode initialize(const string& entryPoint);
        void warmup();
        void shutdown();
        void startSplashScreen();
        void stopSplashScreen();
        void restoreMainWindowGeometry();
        void hideMainWindowForHandoff() noexcept;
        void revealMainWindowAfterHandoff() noexcept;
        void applyPause() noexcept;
        void warmupSplashUntilSceneReady();
        [[nodiscard]] ErrorCode loadStartupSceneBehindSplash();
        bool presentLoadingFrame();
        void renderSplash( const vec2<U16>& drawableSize );
        bool splashRevealReady() const;
        void onSplashPresented() noexcept;
        void onSplashScenePresented() noexcept;
        void updateLoopTiming();
        bool mainLoopScene(FrameEvent& evt);
        void recordSimulationPerf(U64 frameTickUS);
        bool presentToScreen(FrameEvent& evt);

        bool onWindowSizeChange(const SizeChangeParams& params);
        bool onResolutionChange(const SizeChangeParams& params);

    private:
        struct InputInterfacePair
        {
            InputInterfacePair() = default;
            InputInterfacePair(InputAggregatorInterface* ptr, InputConsumerType type)
                : _ptr(ptr)
                , _type(type)
            {
            }

            InputAggregatorInterface* _ptr{nullptr};
            InputConsumerType _type{ InputConsumerType::COUNT };
        };

        [[nodiscard]] bool acceptsInput( const InputInterfacePair& consumer ) const noexcept;
        /// Moves the event to rendering resolution pixels for the GUI and the scene. An open editor needs window units and
        /// converts the event itself before passing it on.
        void convertMousePosition( Input::MouseEvent& eventInOut ) const noexcept;

        /// Text input, which the gate does not track, is dropped while a playback runs
        [[nodiscard]] bool dropsDeviceInput() const noexcept;
        /// False when the device input gate drops the event
        [[nodiscard]] bool admitsJoystick( const Input::JoystickEvent& event ) noexcept;
        /// Consumes the editor-build recording hotkey, its repeats and its release. Sees device key events only, playback or not.
        [[nodiscard]] bool handleRecordingHotkey( const Input::KeyEvent& event );
        [[nodiscard]] bool beginInputRecording( const ResourcePath& targetPath, std::string_view fileName, bool midSession, const Input::RecordingHotkey* hotkey );
        bool finishInputRecording( const Input::RecordingHotkey* hotkey );
        void startHotkeyRecording();
        void stopFullInputRecording();
        void updateInputPlayback();

        fixed_vector<InputInterfacePair, to_base(InputConsumerType::COUNT), true> _inputConsumers{};
        InputConsumerLock _inputConsumerLock{};

        Input::InputRecorder _inputRecorder{};
        Input::InputPlayer _inputPlayer{};
        Input::DeviceInputGate _deviceInputGate{};
        ResourcePath _inputRecordingPath{};
        string _inputRecordingFile{};
        U64 _simulationTick{ 0u };
        Input::RecordingHotkey _recordingHotkey{};
        /// Input routed now comes from the player or the gate, not a device: it skips the hotkey and the gate
        bool _deliveringScriptedInput{ false };
        bool _recordingHotkeyHeld{ false };

        vector<Rect<I32>> _targetViewports{};

        Time::ProfileTimer& _appLoopTimerMain;
        Time::ProfileTimer& _appLoopTimerInternal;
        Time::ProfileTimer& _frameTimer;
        Time::ProfileTimer& _appIdleTimer;
        Time::ProfileTimer& _appScenePass;
        Time::ProfileTimer& _sceneUpdateTimer;
        Time::ProfileTimer& _sceneUpdateLoopTimer;
        Time::ProfileTimer& _cameraMgrTimer;
        Time::ProfileTimer& _flushToScreenTimer;
        Time::ProfileTimer& _preRenderTimer;
        Time::ProfileTimer& _postRenderTimer;
        vector<Time::ProfileTimer*> _renderTimer{};

        std::atomic_bool _splashScreenUpdating{};
        std::atomic_bool _splashPresenting{};
        std::unique_ptr<GUISplash> _splashScreen;
        D64 _splashStartUS = 0.0;
        vec2<U16> _splashLastDrawableSize{};
        U8 _splashStableFrames = 0u;
        U8 _splashHandoffOpacity = U8_MAX;
        bool _splashShown = false;
        bool _splashScenePresentationPending = false;
        bool _splashScenePresented = false;
        bool _splashRevealTimedOut = false;
        bool _splashHiddenForHandoff = false;

        EngineCommandLine _commandLine;

        bool _openEditorAtStartup{ false };
        bool _startupAssetLoad{ false };

        /// Fixed tick CPU time, measured only for performance smoke runs.
        struct SimulationPerfCounters
        {
            U64 _totalUS{ 0u };
            U64 _maxTickUS{ 0u };
            U64 _maxFrameUS{ 0u };
            U32 _ticks{ 0u };
            U32 _frames{ 0u };
        };
        SimulationPerfCounters _simulationPerf{};

        Rect<I32> _prevViewport = { -1, -1, -1, -1 };
        U8 _prevPlayerCount = 0u;
#if DVD_ALLOCATION_TRACKING
        Memory::FrameAllocationSnapshot _lastAllocationSnapshot{};
        I64 _diagAllocSceneGUID{ -1 };
        U32 _diagAllocWarmupFrames{ 0u };
        U8 _lastFrameFixedSteps{ 0u };
#endif
};

namespace Attorney
{
    class KernelApplication
    {
        static ErrorCode initialize(Kernel* kernel, const string& entryPoint)
        {
            return kernel->initialize(entryPoint);
        }

        static void shutdown(Kernel* kernel)
        {
            kernel->shutdown();
        }

        static bool onWindowSizeChange(Kernel* kernel, const SizeChangeParams& params)
        {
            return kernel->onWindowSizeChange(params);
        }

        static bool onResolutionChange(Kernel* kernel, const SizeChangeParams& params)
        {
            return kernel->onResolutionChange(params);
        }

        static void warmup(Kernel* kernel)
        {
            kernel->warmup();
        }

        static void onLoop(Kernel* kernel)
        {
            kernel->onLoop();
        }

        friend class Divide::Application;
    };

    class KernelDebugInterface {
        static const LoopTimingData& timingData(const Kernel& kernel) noexcept {
            return kernel._timingData;
        }

#if DVD_ALLOCATION_TRACKING
        static const Memory::FrameAllocationSnapshot& lastAllocationSnapshot(const Kernel& kernel) noexcept {
            return kernel._lastAllocationSnapshot;
        }
#endif

        friend struct Divide::DebugInterface;
    };

    class KernelGFXDevice {
        static bool splashPresenting(const Kernel& kernel) noexcept {
            return kernel._splashPresenting.load(std::memory_order_acquire);
        }

        static bool scenePresentationPending(const Kernel& kernel) noexcept {
            return kernel._splashScenePresentationPending;
        }

        static void splashPresented( Kernel& kernel ) noexcept
        {
            kernel.onSplashPresented();
        }

        static void scenePresented(Kernel& kernel) noexcept {
            kernel.onSplashScenePresented();
        }

        [[nodiscard]] static bool AcceptIncompleteFrame( Kernel& kernel );

        friend class Divide::GFXDevice;
        friend class Divide::RenderPassManager;
    };
};

};  // namespace Divide

#endif  //DVD_CORE_KERNEL_H_
