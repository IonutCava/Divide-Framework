#pragma once
// Copyright (c) 2026 DIVIDE-Studio


#include "Core/Memory/Headers/AllocationTracker.h"

#include <atomic>
#include <cstdio>
#include <string_view>

namespace Divide
{
    class Scene;
    struct ImageReadbackData;
    struct LoopTimingData;
    enum class MaterialDebugFlag : U8;
}

namespace Divide::RenderSmokeTest
{
    enum class ParseResult : U8
    {
        DISABLED,
        ENABLED,
        ERROR
    };

    enum class Backend : U8
    {
        VULKAN,
        OPENGL,
        /// Checks a session without pictures: the run counts simulation ticks instead of presents and takes no captures
        NONE
    };

    [[nodiscard]] constexpr const char* BackendName( const Backend backend ) noexcept
    {
        switch ( backend )
        {
            case Backend::OPENGL: return "OpenGL";
            case Backend::NONE:   return "None";
            case Backend::VULKAN:
            default:              return "Vulkan";
        }
    }

    /// What a run on this backend counts towards its target
    [[nodiscard]] constexpr const char* ProgressUnit( const Backend backend ) noexcept
    {
        return backend == Backend::NONE ? "ticks" : "presents";
    }

    enum class MidFrameAllocMode : U8
    {
        OFF = 0u,
        REPORT,
        GATE
    };

    [[nodiscard]] constexpr const char* MidFrameAllocModeName( const MidFrameAllocMode mode ) noexcept
    {
        switch ( mode )
        {
            case MidFrameAllocMode::REPORT: return "report";
            case MidFrameAllocMode::GATE:   return "gate";
            case MidFrameAllocMode::OFF:
            default:                        return "off";
        }
    }

    [[nodiscard]] constexpr bool InitialSimulationPaused( const bool smokeEnabled, const bool normalPaused,
                                                          const bool pausedEditorRequested ) noexcept
    {
        return smokeEnabled ? pausedEditorRequested : normalPaused;
    }

    /// Presents saved as numbered PNGs: every _every-th counted present from _first to _last, inclusive. _every == 0 disables it.
    struct FrameCaptureRange
    {
        U32 _first{ 1u };
        U32 _last{ 0u };
        U32 _every{ 0u };
    };

    [[nodiscard]] constexpr bool ShouldCaptureFrame( const U32 present, const FrameCaptureRange& range ) noexcept
    {
        return range._every != 0u && present >= range._first && present <= range._last && present % range._every == 0u;
    }

    [[nodiscard]] constexpr U32 FrameCaptureCount( const FrameCaptureRange& range ) noexcept
    {
        if ( range._every == 0u || range._first == 0u || range._first > range._last )
        {
            return 0u;
        }
        return range._last / range._every - ( range._first - 1u ) / range._every;
    }

    /// Camera track time shown by the frame rendered after presentsBefore counted presents
    [[nodiscard]] constexpr U64 CameraScriptTimeUS( const U32 presentsBefore, const U64 stepUS ) noexcept
    {
        return stepUS != 0u && to_U64( presentsBefore ) > std::numeric_limits<U64>::max() / stepUS
             ? std::numeric_limits<U64>::max()
             : to_U64( presentsBefore ) * stepUS;
    }

    /// Schedule the simulation pose for the next counted present, keeping application time real.
    void UpdateCaptureTiming( LoopTimingData& timing, U64 elapsedTimeUSApp, U32 presentsBefore ) noexcept;

    /// Options::_msaaSamples value when the run keeps rendering.MSAASamples from Config/Config.xml
    inline constexpr U8 MSAA_SAMPLES_FROM_CONFIG = U8_MAX;

    /// Highest --smokeLogicalCores value
    inline constexpr U8 MAX_LOGICAL_CORES = 64u;

    [[nodiscard]] constexpr bool IsValidMSAASampleCount( const U32 samples ) noexcept
    {
        return samples == 0u || samples == 2u || samples == 4u || samples == 8u || samples == 16u;
    }

    /// Options::_parallaxQuality value when the run keeps rendering.parallax.quality from Config/Config.xml
    inline constexpr U8 PARALLAX_QUALITY_FROM_CONFIG = U8_MAX;

    struct Options
    {
        std::string _outputDirectory{};
        std::string _runID{};
        std::string _expectedGPU{};
        std::string _project{};
        std::string _scene{};
        std::string _materialView{};
        /// Built-in camera script name or .camtrack path; empty when no camera script was requested
        std::string _cameraScript{};
        U64 _cameraStepUS{ Config::SmokeCapture::DEFAULT_CAMERA_STEP_US };
        FrameCaptureRange _frameCapture{};
        /// Simulation ticks on the None backend
        U32 _targetPresents{ 300u };
        U32     _resetSimulationAtPresent{ 0u }; ///< 0: no reset
        Backend _backend{ Backend::VULKAN };
        U8 _msaaSamples{ MSAA_SAMPLES_FROM_CONFIG };
        U8 _parallaxQuality{ PARALLAX_QUALITY_FROM_CONFIG };
        // Perf mode only: runs as if the machine had this many CPU threads. Zero uses all of them.
        U8 _logicalCores{ 0u };
        bool _debugger{ false };
        bool _windowCapture{ false };
        bool _supervisorGate{ false };
        bool _renderDocCapture{ false };
        bool _pausedEditor{ false };
        bool _pipelineTrace{ false };
        // Performance capture mode: render API validation/debug output is disabled. Not valid for acceptance runs.
        bool _perfMode{ false };
        // Perf mode only: splits per-pass GPU timings by debug scope (adds GPU timestamps per scope).
        bool _gpuScopeTimings{ false };
        bool _serialViewRecording{ false };
        bool _disableBindingCache{ false };
        bool _freezeSimulation{ false };
        bool _fixedCaptureStep{ false };
        // Scene music stays off in smoke runs unless explicitly requested.
        bool _music{ false };
        // Effective render API validation features. Perf mode clears all three; sync validation is Vulkan-only and
        // synchronous debug output is OpenGL-only, so the other backend always records them as off.
        bool _apiBestPractices{ true };
        bool _apiSyncValidation{ true };
        bool _apiSyncDebugOutput{ false };
        MidFrameAllocMode _midFrameAllocs{ MidFrameAllocMode::OFF };
    };

    struct StartupCompatibility
    {
        bool _disableRenderAPIDebugging{ false };
        bool _disableEditor{ false };
    };

    struct PipelineTraceStage
    {
        const char* _name{ nullptr };
        U64 _module{ 0u };
        U32 _stage{ 0u };
        U32 _generation{ 0u };
    };

    [[nodiscard]] bool WritePipelineTrace( std::FILE* output, const char* program, I64 guid, bool graphics, bool wireframe,
                                           std::span<const PipelineTraceStage> stages ) noexcept;

    [[nodiscard]] constexpr bool IsValidContentName( const std::string_view name ) noexcept
    {
        if ( name.empty() || name.size() > 64u || name.front() == ' ' || name.back() == ' ' )
        {
            return false;
        }
        for ( const char character : name )
        {
            if ( !( character >= 'a' && character <= 'z' ) &&
                 !( character >= 'A' && character <= 'Z' ) &&
                 !( character >= '0' && character <= '9' ) &&
                 character != '-' && character != '_' && character != ' ' )
            {
                return false;
            }
        }
        return true;
    }

    [[nodiscard]] ParseResult ParseOptions( std::span<const std::string_view> arguments, Options& optionsOut, std::string& errorOut,
                                            StartupCompatibility compatibility = {} );

    [[nodiscard]] constexpr I32 HexDigit( const char character ) noexcept
    {
        if ( character >= '0' && character <= '9' ) { return character - '0'; }
        if ( character >= 'a' && character <= 'f' ) { return character - 'a' + 10; }
        if ( character >= 'A' && character <= 'F' ) { return character - 'A' + 10; }
        return -1;
    }

    [[nodiscard]] constexpr bool IsValidGPUUUID( const std::string_view uuid ) noexcept
    {
        if ( uuid.size() != 32u ) { return false; }
        for ( const char character : uuid )
        {
            if ( HexDigit( character ) < 0 ) { return false; }
        }
        return true;
    }

    [[nodiscard]] constexpr bool MatchesGPUUUID( const std::span<const U8> bytes, const std::string_view uuid ) noexcept
    {
        if ( bytes.size() != 16u || !IsValidGPUUUID( uuid ) ) { return false; }
        for ( size_t i = 0u; i < bytes.size(); ++i )
        {
            if ( to_U32( HexDigit( uuid[i * 2u] ) ) != ( to_U32( bytes[i] ) >> 4u ) ||
                 to_U32( HexDigit( uuid[i * 2u + 1u] ) ) != ( to_U32( bytes[i] ) & 15u ) )
            {
                return false;
            }
        }
        return true;
    }

    [[nodiscard]] constexpr bool RGBA8ReadbackSize( const U32 width, const U32 height, size_t& sizeOut ) noexcept
    {
        if ( width == 0u || height == 0u || width > U16_MAX || height > U16_MAX )
        {
            return false;
        }
        const size_t rowSize = to_size( width ) * 4u;
        if ( to_size( height ) > std::numeric_limits<size_t>::max() / rowSize )
        {
            return false;
        }
        sizeOut = rowSize * to_size( height );
        return true;
    }

    enum class SupervisorGateResult : U8
    {
        RELEASED,
        TIMED_OUT,
        INVALID
    };

    [[nodiscard]] SupervisorGateResult WaitForSupervisorGate( const std::string& outputDirectory, U32 timeoutMilliseconds ) noexcept;

    [[nodiscard]] constexpr bool IsQueueSubmitDeviceLossResult( const bool submitActive,
                                                               const std::string_view messageID,
                                                               const std::string_view message ) noexcept
    {
        return submitActive &&
               messageID == "BestPractices-Error-Result" &&
               ( message.starts_with( "vkQueueSubmit(): Returned error VK_ERROR_DEVICE_LOST." ) ||
                 message.starts_with( "vkQueueSubmit2(): Returned error VK_ERROR_DEVICE_LOST." ) );
    }

    [[nodiscard]] constexpr bool IsTimelineDeviceLossResult( const bool timelineOpActive,
                                                             const std::string_view messageID,
                                                             const std::string_view message ) noexcept
    {
        return timelineOpActive &&
               messageID == "BestPractices-Error-Result" &&
               ( message.starts_with( "vkGetSemaphoreCounterValue(): Returned error VK_ERROR_DEVICE_LOST." ) ||
                 message.starts_with( "vkWaitSemaphores(): Returned error VK_ERROR_DEVICE_LOST." ) );
    }

    [[nodiscard]] constexpr bool IsEligiblePresent( const bool sceneReady,
                                                    const bool sceneFrame,
                                                    const bool mainWindow,
                                                    const bool successful,
                                                    const bool recreating ) noexcept
    {
        return sceneReady && sceneFrame && mainWindow && successful && !recreating;
    }

    [[nodiscard]] constexpr bool IsSuccessfulResult( const bool engineClean, const bool normalStop, const bool ready ) noexcept
    {
        return engineClean && normalStop && ready;
    }

    enum class RunOutcome : U8
    {
        SUCCESS = 0,
        FAILED,
        /// The user confirmed quitting before the target and the engine shut down cleanly
        USER_CLOSED
    };

    [[nodiscard]] constexpr RunOutcome ClassifyResult( const bool engineClean, const bool normalStop, const bool ready, const bool userQuit ) noexcept
    {
        if ( IsSuccessfulResult( engineClean, normalStop, ready ) )
        {
            return RunOutcome::SUCCESS;
        }
        return engineClean && normalStop && userQuit ? RunOutcome::USER_CLOSED : RunOutcome::FAILED;
    }

    class FirstFailureLatch
    {
    public:
        [[nodiscard]] bool tryClaim() noexcept
        {
            bool expected = false;
            return _claimed.compare_exchange_strong( expected, true, std::memory_order_acq_rel );
        }

    private:
        std::atomic_bool _claimed{ false };
    };

    class Progress
    {
    public:
        explicit Progress( U32 targetPresents, bool requireWindowCapture = false ) noexcept;

        void reset( U32 targetPresents, bool requireWindowCapture = false ) noexcept;
        /// For sessions without pictures: the run is complete after targetTicks simulation ticks of a ready scene
        void resetForTicks( U32 targetTicks ) noexcept;
        [[nodiscard]] bool consumeSimulationReset( U32 atPresent ) noexcept;
        void markSceneReady() noexcept;
        void beginFrame() noexcept;
        void markSceneFrame() noexcept;
        /// A program the requested material view needs was still building this frame: the capture waits for a later one
        void markViewPending() noexcept;
        [[nodiscard]] bool recordPresent( bool mainWindow, bool successful, bool recreating ) noexcept;
        [[nodiscard]] bool recordTick( bool simulationFrozen ) noexcept;
        [[nodiscard]] bool tryBeginCapture( bool requireSceneFrame = false ) noexcept;
        void finishCapture( bool successful ) noexcept;
        [[nodiscard]] bool awaitingWindowCapture() const noexcept;
        void finishWindowCapture( bool successful ) noexcept;
        void fail() noexcept;

        [[nodiscard]] U32 presentCount() const noexcept;
        [[nodiscard]] U32 tickCount() const noexcept;
        [[nodiscard]] bool sceneReady() const noexcept;
        [[nodiscard]] bool readyToStop() const noexcept;

    private:
        U32 _targetPresents;
        std::atomic<U32> _presentCount{ 0u };
        std::atomic<U32> _tickCount{ 0u };
        std::atomic_bool _sceneReady{ false };
        std::atomic_bool _sceneFrame{ false };
        std::atomic_bool _viewPending{ false };
        std::atomic_bool _captureStarted{ false };
        std::atomic_bool _captureComplete{ false };
        std::atomic_bool _windowCaptureComplete{ false };
        std::atomic_bool _failed{ false };
        bool _requireWindowCapture;
        bool _countTicks{ false };
        bool             _simulationResetConsumed{ false };
    };

    namespace RuntimeOptions
    {
        enum class OptionBit : U32
        {
            ENABLED = 1u << 0u,
            PAUSED_EDITOR = 1u << 1u,
            WINDOW_CAPTURE = 1u << 2u,
            RENDERDOC_CAPTURE = 1u << 3u,
            PIPELINE_TRACE = 1u << 4u,
            PERF_MODE = 1u << 5u,
            GPU_SCOPE_TIMINGS = 1u << 6u,
            SERIAL_VIEW_RECORDING = 1u << 7u,
            BINDING_CACHE_DISABLED = 1u << 8u,
            MID_FRAME_ALLOCS_REPORT = 1u << 9u,
            MID_FRAME_ALLOCS_GATE = 1u << 10u,
            CAMERA_SCRIPT = 1u << 11u,
            FREEZE_SIMULATION = 1u << 12u,
            FRAME_CAPTURE = 1u << 13u,
            MUSIC = 1u << 14u,
            API_BEST_PRACTICES = 1u << 15u,
            API_SYNC_VALIDATION = 1u << 16u,
            API_SYNC_DEBUG_OUTPUT = 1u << 17u,
            FIXED_CAPTURE_STEP = 1u << 18u
        };

        // Written once by Configure() before the engine starts any other thread, then only read.
        // Only bits of an enabled run are ever set, so every accessor below already implies Enabled().
        extern std::atomic<U32> g_options;
        // Written once by Configure() with g_options; MSAA_SAMPLES_FROM_CONFIG unless the run overrides it.
        extern std::atomic<U8> g_msaaSamples;
        // As g_msaaSamples; PARALLAX_QUALITY_FROM_CONFIG unless the run overrides it.
        extern std::atomic<U8> g_parallaxQuality;
        // Written once by Configure() with g_options; zero unless the run limits its CPU threads.
        extern std::atomic<U8> g_logicalCores;

        [[nodiscard]] inline bool HasOption( const OptionBit option ) noexcept
        {
            return ( g_options.load( std::memory_order_relaxed ) & to_base( option ) ) != 0u;
        }
    }

    [[nodiscard]] bool Configure( std::span<const std::string_view> arguments, StartupCompatibility compatibility = {} );

    // These guard hooks on every frame or draw, so they are a single inlined load rather than a call.
    [[nodiscard]] inline bool Enabled() noexcept { return RuntimeOptions::HasOption( RuntimeOptions::OptionBit::ENABLED ); }
    [[nodiscard]] inline bool PausedEditorRequested() noexcept { return RuntimeOptions::HasOption( RuntimeOptions::OptionBit::PAUSED_EDITOR ); }
    [[nodiscard]] inline bool WindowCaptureRequested() noexcept { return RuntimeOptions::HasOption( RuntimeOptions::OptionBit::WINDOW_CAPTURE ); }
    [[nodiscard]] inline bool RenderDocCaptureRequested() noexcept { return RuntimeOptions::HasOption( RuntimeOptions::OptionBit::RENDERDOC_CAPTURE ); }
    [[nodiscard]] inline bool PipelineTraceRequested() noexcept { return RuntimeOptions::HasOption( RuntimeOptions::OptionBit::PIPELINE_TRACE ); }
    [[nodiscard]] inline bool PerfModeRequested() noexcept { return RuntimeOptions::HasOption( RuntimeOptions::OptionBit::PERF_MODE ); }
    [[nodiscard]] inline bool GPUScopeTimingsRequested() noexcept { return RuntimeOptions::HasOption( RuntimeOptions::OptionBit::GPU_SCOPE_TIMINGS ); }
    [[nodiscard]] inline bool SerialViewRecordingRequested() noexcept { return RuntimeOptions::HasOption( RuntimeOptions::OptionBit::SERIAL_VIEW_RECORDING ); }
    [[nodiscard]] inline bool BindingCacheDisabledRequested() noexcept { return RuntimeOptions::HasOption( RuntimeOptions::OptionBit::BINDING_CACHE_DISABLED ); }
    [[nodiscard]] inline bool CameraScriptRequested() noexcept { return RuntimeOptions::HasOption( RuntimeOptions::OptionBit::CAMERA_SCRIPT ); }
    [[nodiscard]] inline bool FreezeSimulationRequested() noexcept { return RuntimeOptions::HasOption( RuntimeOptions::OptionBit::FREEZE_SIMULATION ); }
    [[nodiscard]] inline bool FixedCaptureStepRequested() noexcept { return RuntimeOptions::HasOption( RuntimeOptions::OptionBit::FIXED_CAPTURE_STEP ); }
    [[nodiscard]] inline bool FrameCaptureRequested() noexcept { return RuntimeOptions::HasOption( RuntimeOptions::OptionBit::FRAME_CAPTURE ); }
    [[nodiscard]] inline bool MusicRequested() noexcept { return RuntimeOptions::HasOption( RuntimeOptions::OptionBit::MUSIC ); }
    [[nodiscard]] inline bool APIBestPracticesRequested() noexcept { return RuntimeOptions::HasOption( RuntimeOptions::OptionBit::API_BEST_PRACTICES ); }
    [[nodiscard]] inline bool APISyncValidationRequested() noexcept { return RuntimeOptions::HasOption( RuntimeOptions::OptionBit::API_SYNC_VALIDATION ); }
    [[nodiscard]] inline bool APISyncDebugOutputRequested() noexcept { return RuntimeOptions::HasOption( RuntimeOptions::OptionBit::API_SYNC_DEBUG_OUTPUT ); }
    [[nodiscard]] inline U8 RequestedMSAASamples() noexcept { return RuntimeOptions::g_msaaSamples.load( std::memory_order_relaxed ); }
    [[nodiscard]] inline U8 RequestedParallaxQuality() noexcept { return RuntimeOptions::g_parallaxQuality.load( std::memory_order_relaxed ); }
    [[nodiscard]] inline U8 RequestedLogicalCores() noexcept { return RuntimeOptions::g_logicalCores.load( std::memory_order_relaxed ); }
    [[nodiscard]] inline bool MidFrameAllocsActive() noexcept
    {
#if DVD_ALLOCATION_TRACKING
        constexpr U32 mask = to_base( RuntimeOptions::OptionBit::MID_FRAME_ALLOCS_REPORT ) |
                             to_base( RuntimeOptions::OptionBit::MID_FRAME_ALLOCS_GATE );
        return ( RuntimeOptions::g_options.load( std::memory_order_relaxed ) & mask ) != 0u;
#else
        return false;
#endif
    }
    [[nodiscard]] inline bool MidFrameAllocsGateRequested() noexcept
    {
        return RuntimeOptions::HasOption( RuntimeOptions::OptionBit::MID_FRAME_ALLOCS_GATE );
    }

    struct MidFrameAllocSummary
    {
        MidFrameAllocMode _mode{ MidFrameAllocMode::OFF };
        U32 _warmupPresents{ 0u };
        U32 _targetPresents{ 0u };
        U64 _measuredFrames{ 0u };
        U64 _measuredPresents{ 0u };
        U64 _fixedStepsTotal{ 0u };
        U64 _minimizedFrames{ 0u };
        U64 _disallowedCountTotal{ 0u };
        U64 _disallowedCountMax{ 0u };
        U64 _disallowedBytesTotal{ 0u };
        U64 _disallowedBytesMax{ 0u };
        U64 _disallowedPeakRequestMax{ 0u };
        U64 _allowedCountTotal{ 0u };
        U64 _allowedCountMax{ 0u };
        U64 _allowedBytesTotal{ 0u };
        U64 _allowedBytesMax{ 0u };
        U64 _allowedPeakRequestMax{ 0u };
        std::array<Memory::AllocationBucket, Config::AllocationTracking::MAX_ALLOW_REASONS> _allowedByReason{};
        std::array<U64, to_base( Memory::AllocationOrigin::COUNT )> _originTotals{};
        std::array<Memory::AllocationTagBucket, to_base( Memory::AllocationPhase::COUNT )> _phaseTotals{};
        std::array<Memory::AllocationBucket, to_base( Memory::ExternalAllocationOrigin::COUNT )> _externalTotals{};
        U64 _unticketedWaits{ 0u };
        U64 _lateAdmissions{ 0u };
        U32 _firstOffendingEpoch{ 0u };
        U32 _firstOffendingPresent{ 0u };
        bool _optickCaptureDetected{ false };
        bool _hasGlobalNewObserver{ false };
        bool _coverageOk{ false };
        bool _budgetOk{ false };
        const char* _failureReason{ "none" };
        const char* _renderOutcome{ "failed" };
        const char* _allocOutcome{ "mid_frame_alloc_coverage" };
    };

    class MidFrameAllocReducer
    {
    public:
        void reset( MidFrameAllocMode mode, U32 warmupPresents, U32 targetPresents ) noexcept;
        void markWindowStart( bool optickCaptureActive, U64 optickCaptureGeneration ) noexcept;
        void recordSample( const Memory::FrameAllocationSnapshot& snapshot,
                           U32 presentsBefore,
                           U32 presentsAfter,
                           bool optickCaptureActive,
                           U64 optickCaptureGeneration ) noexcept;
        void recordUnarmedLoop( U32 presentsBefore,
                                U32 presentsAfter,
                                bool frameStartedOk,
                                bool wasMinimized,
                                bool optickCaptureActive,
                                U64 optickCaptureGeneration ) noexcept;
        [[nodiscard]] MidFrameAllocSummary finalize( bool renderSuccess,
                                                     bool optickCaptureActive,
                                                     U64 optickCaptureGeneration,
                                                     bool hasGlobalNewObserver = Memory::HasGlobalNewObserver() ) const noexcept;

    private:
        void latchCoverageFailure( const char* reason ) noexcept;
        void checkOptickCapture( bool optickCaptureActive, U64 optickCaptureGeneration ) noexcept;
        void checkPresentProgression( U32 presentsBefore, U32 presentsAfter ) noexcept;

        MidFrameAllocMode _mode{ MidFrameAllocMode::OFF };
        U32 _warmupPresents{ 0u };
        U32 _targetPresents{ 0u };
        U32 _expectedNextPresent{ 0u };
        bool _windowEntered{ false };
        U64 _warmupCaptureGen{ 0u };
        bool _optickCaptureDetected{ false };
        const char* _coverageFailure{ nullptr };

        U64 _measuredFrames{ 0u };
        U64 _measuredPresents{ 0u };
        U64 _fixedStepsTotal{ 0u };
        U64 _minimizedFrames{ 0u };
        U64 _disallowedCountTotal{ 0u };
        U64 _disallowedCountMax{ 0u };
        U64 _disallowedBytesTotal{ 0u };
        U64 _disallowedBytesMax{ 0u };
        U64 _disallowedPeakRequestMax{ 0u };
        U64 _allowedCountTotal{ 0u };
        U64 _allowedCountMax{ 0u };
        U64 _allowedBytesTotal{ 0u };
        U64 _allowedBytesMax{ 0u };
        U64 _allowedPeakRequestMax{ 0u };
        std::array<Memory::AllocationBucket, Config::AllocationTracking::MAX_ALLOW_REASONS> _allowedByReason{};
        std::array<U64, to_base( Memory::AllocationOrigin::COUNT )> _originTotals{};
        decltype( MidFrameAllocSummary::_phaseTotals ) _phaseTotals{};
        std::array<Memory::AllocationBucket, to_base( Memory::ExternalAllocationOrigin::COUNT )> _externalTotals{};
        U64 _unticketedWaits{ 0u };
        U64 _lateAdmissions{ 0u };
        U32 _firstOffendingEpoch{ 0u };
        U32 _firstOffendingPresent{ 0u };
    };

    [[nodiscard]] std::string FormatMidFrameAllocRecord( const Options& options,
                                                         const MidFrameAllocSummary& summary,
                                                         bool multiLineResultFile );

    [[nodiscard]] bool InMidFrameAllocMeasurementWindow( U32 presentsBefore ) noexcept;
    void RecordAllocationSample( const Memory::FrameAllocationSnapshot& snapshot, U32 presentsBefore, U32 presentsAfter ) noexcept;
    void RecordUnarmedLoop( U32 presentsBefore, U32 presentsAfter, bool frameStartedOk, bool wasMinimized ) noexcept;
    [[nodiscard]] Backend SelectedBackend() noexcept;
    [[nodiscard]] const std::string& OutputDirectory() noexcept;
    [[nodiscard]] const std::string& ExpectedGPU() noexcept;
    [[nodiscard]] const std::string& Project() noexcept;
    [[nodiscard]] const std::string& Scene() noexcept;
    [[nodiscard]] MaterialDebugFlag MaterialView() noexcept;
    void ReportGPU( const char* uuid, const char* name ) noexcept;
    void ReportOpenGLSPIRVSupport( const char* level ) noexcept;
    void ReportGPUCandidate( size_t index, bool selected, bool supported, const char* type, U64 deviceLocalMiB, const char* apiVersion,
                             const char* reason, const char* uuid, const char* name ) noexcept;
    void ReportGPUPreference( const char* outcome, const char* uuid, const char* name ) noexcept;
    void ReportVulkanLoaderWarning( std::string_view message ) noexcept;
    void ReportDeviceFaultSupport( bool enabled, bool vendorBinary ) noexcept;
    void ReportVulkanToolEnumerationSkipped() noexcept;
    void ReportPipelineTrace( const char* program, I64 guid, bool graphics, bool wireframe,
                              std::span<const PipelineTraceStage> stages ) noexcept;
    [[nodiscard]] bool WriteDeviceFaultBinary( std::span<const U8> bytes ) noexcept;
    void MarkSceneReady() noexcept;
    /// Main thread. One splash frame presented while the startup scene loads on a loader thread; gapUS is the time since the previous one.
    void RecordSceneLoadPresent( U64 gapUS ) noexcept;
    /// Main thread, at each graphics backend frame end: GPU resources still queued for deferred deletion, how many of them
    /// wait for upload submissions to complete, and whether any upload submission was still pending.
    void RecordDeferredDeletionBacklog( U64 pending, U64 waitingOnUploads, bool uploadsPending ) noexcept;
    /// Emits SCENE_LOAD_PRESENTS (count, gap statistics, frames over the Config::Startup::LOADING_PRESENT_BUDGET_MS budget) for the finished load,
    /// then SCENE_LOAD_DEFERRED_DELETES with the deferred deletion backlog peaks recorded up to that point (omitted when the backend recorded none).
    void ReportSceneLoad( U64 loadUS, bool success ) noexcept;
    /// A scene self-check that must finish before the run ends: ReadyToStop() waits for it, and
    /// Complete() fails a run that stopped with one still pending
    void BeginSceneCheck() noexcept;
    void EndSceneCheck() noexcept;
    void BeginFrame() noexcept;
    void SkipCaptureFrame() noexcept;
    [[nodiscard]] U64 CapturePostFXStepUS( U64 gameTimeUS ) noexcept;
    void MarkSceneFrame( U64 sceneRuntimeUS ) noexcept;
    void ConfigureMaterialView() noexcept;
    void SavePresentedCapture( const ImageReadbackData& scene, const ImageReadbackData& editor );
    bool RecordPresent( bool mainWindow, bool successful, bool recreating ) noexcept;
    /// Main thread, after each fixed step. Only runs on the None backend count it, and only if the simulation moved.
    void RecordTick( bool simulationFrozen ) noexcept;
    [[nodiscard]] bool TryBeginCapture() noexcept;
    void FinishCapture( bool successful ) noexcept;
    void FinishWindowCapture( bool successful ) noexcept;
    [[nodiscard]] bool ReadyToStop() noexcept;
    [[nodiscard]] U32 PresentCount() noexcept;
    [[nodiscard]] bool SceneReady() noexcept;
    [[nodiscard]] const std::string& CameraScriptSource() noexcept;
    [[nodiscard]] U64 CameraStepUS() noexcept;
    void                             ReportSimulationReset( const Divide::Scene& scene );
    void                             OnSceneFrameStart( Divide::Scene& scene );
    void ReportCameraScriptStart( size_t keyCount, U64 durationUS ) noexcept;
    void ReportCameraScriptEnd( U32 present ) noexcept;
    /// True if the counted present should be saved to frames/ and the byte limit has not been reached
    [[nodiscard]] bool FrameCaptureDue( U32 present ) noexcept;
    /// Writes "frames/frame-KKKKKK.png" (relative to the output directory) into buffer
    void FrameCaptureRelativePath( U32 present, std::span<char> buffer ) noexcept;
    struct ParallaxMetrics
    {
        size_t _materials = 0u;
        size_t _layers = 0u;
        size_t _decals = 0u;
        U64 _meshPixels = 0u;
        U64 _terrainPixels = 0u;
        U64 _terrainLayerPixels = 0u;
        U64 _decalRays = 0u;
        U64 _steps = 0u;
        U32 _maxSteps = 0u;
        U32 _overflowPixels = 0u;
    };

    [[nodiscard]] ParallaxMetrics MeasureParallax( const ImageReadbackData& data, bool sources ) noexcept;
    void RecordScenePixels( U32 present, const ImageReadbackData& data ) noexcept;
    void RecordMissingHeightImport() noexcept;
    void RecordBC4LoadFailure() noexcept;
    void RecordFrameCapture( U32 present, U64 bytes ) noexcept;
    /// Saves the scene image of a counted present under frames/ and records it. Ends the run if the image cannot be saved.
    void SaveFrameCapture( U32 present, const ImageReadbackData& image );
    void RecordAppStop( bool normalStop ) noexcept;
    /// The first lines of result.txt. progress is in the backend's own unit
    [[nodiscard]] std::string FormatResultRecord( const Options& options, std::string_view status, U32 progress );
    void RecordUserQuit() noexcept;
    /// Whether the process may exit with code 0: after a success or a clean user stop
    [[nodiscard]] bool Complete( bool engineClean ) noexcept;

    [[nodiscard]] std::FILE* BeginFailure( const char* kind ) noexcept;
    [[noreturn]] void EndFailure( std::FILE* output, int exitCode ) noexcept;
    [[noreturn]] void Fail( const char* kind, const char* detail, int exitCode ) noexcept;

    constexpr int VALIDATION_FAILURE_EXIT = 86;
    constexpr int DEVICE_LOST_EXIT = 87;
    constexpr int CAPTURE_FAILURE_EXIT = 88;
    constexpr int IO_FAILURE_EXIT = 89;
    constexpr int SCENE_CHECK_FAILURE_EXIT = 90;
    constexpr int GPU_PREFERENCE_FAILURE_EXIT = 91;
}
