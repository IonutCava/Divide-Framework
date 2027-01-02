// Copyright (c) 2026 DIVIDE-Studio

#include "Headers/RenderSmokeTest.h"
#include "Headers/LoopTimingData.h"
#include "Headers/Profiler.h"
#include "Headers/SmokeCameraScript.h"
#include "Headers/SmokeOutput.h"
#include "Headers/SmokeRuntimeDialogs.h"

#include "Core/Time/Headers/ApplicationTimer.h"
#include "Geometry/Material/Headers/Material.h"
#include "Platform/File/Headers/FileManagement.h"
#include "Platform/Video/Headers/TextureData.h"
#include "Platform/Video/Shaders/Headers/WarmupCounters.h"
#include "Rendering/HeatHaze/Headers/HeatHaze.h"
#include "Rendering/Lighting/Headers/VolumetricScattering.h"
#include "Scenes/Headers/Scene.h"
#include "Utility/Headers/ImageToolsFwd.h"

#include <cstdarg>
#include <cinttypes>
#include <limits>
#include <mutex>

#if defined(IS_WINDOWS_BUILD)
#include <share.h>
#endif

namespace Divide::RenderSmokeTest
{
    std::atomic<U32> RuntimeOptions::g_options{ 0u };
    std::atomic<U8> RuntimeOptions::g_msaaSamples{ MSAA_SAMPLES_FROM_CONFIG };
    std::atomic<U8> RuntimeOptions::g_parallaxQuality{ PARALLAX_QUALITY_FROM_CONFIG };
    std::atomic<U8> RuntimeOptions::g_logicalCores{ 0u };

    void UpdateCaptureTiming( LoopTimingData& timing, const U64 elapsedTimeUSApp, const U32 presentsBefore ) noexcept
    {
        // Present one samples time zero. Retrying an uncounted frame must show the same pose.
        const U64 targetUS = CameraScriptTimeUS( presentsBefore, FIXED_UPDATE_RATE_US );
        timing.update( elapsedTimeUSApp, timing.gameCurrentTimeUS() < targetUS ? FIXED_UPDATE_RATE_US : 0u );
        timing.accumulator( timing.gameTimeDeltaUS() );
    }

    std::FILE* OpenSharedOutput( const std::filesystem::path& path ) noexcept
    {
#if defined(IS_WINDOWS_BUILD)
        return _wfsopen( path.c_str(), L"wb", _SH_DENYNO );
#else
        return std::fopen( path.c_str(), "wb" );
#endif
    }

    bool WritePipelineTrace( std::FILE* output, const char* program, const I64 guid, const bool graphics, const bool wireframe,
                             const std::span<const PipelineTraceStage> stages ) noexcept
    {
        if ( output == nullptr || program == nullptr || *program == '\0' || stages.empty() || ( wireframe && !graphics ) )
        {
            return false;
        }
        for ( const PipelineTraceStage& stage : stages )
        {
            if ( stage._name == nullptr || *stage._name == '\0' )
            {
                return false;
            }
        }

        const char* kind = wireframe ? "wireframe" : ( graphics ? "graphics" : "compute" );
        if ( std::fprintf( output, "PIPELINE_CREATE kind=%s program=%s guid=%" PRId64 " stages=%zu\n",
                           kind, program, guid, stages.size() ) < 0 )
        {
            return false;
        }
        for ( const PipelineTraceStage& stage : stages )
        {
            if ( std::fprintf( output, "PIPELINE_STAGE mask=0x%x generation=%u module=0x%" PRIx64 " name=%s\n",
                               stage._stage, stage._generation, stage._module, stage._name ) < 0 )
            {
                return false;
            }
        }
        return std::fflush( output ) == 0;
    }

    struct AllocationTrackerSmokeAccess
    {
        using ScopedUntracked = Attorney::AllocationTrackerSmoke::ScopedUntracked;
    };

    namespace
    {
        constexpr U32 MAX_TARGET_PRESENTS = 1000000u;

        struct Runtime
        {
            Options _options{};
            Progress _progress{ 300u };
            MidFrameAllocReducer _midFrameAllocReducer{};
            FirstFailureLatch _failureLatch{};
            FirstFailureLatch _materialViewFailure{};
            std::mutex _eventMutex{};
            std::FILE* _events{ nullptr };
            // Camera script and frame capture state is written on the main thread and read by Complete() after the loop
            U64 _cameraTrackDurationUS{ 0u };
            U64 _sceneRuntimeUS{ 0u };
            std::atomic<U32> _missingHeightImports{ 0u };
            std::atomic<U32> _bc4LoadFailures{ 0u };
            U64 _frameCaptureBytes{ 0u };
            std::atomic<U32> _pendingSceneChecks{ 0u };
            U32 _frameCaptures{ 0u };
            U32 _frameFirst{ 0u };
            U32 _frameLast{ 0u };
            bool _cameraScriptStarted{ false };
            bool _skipCaptureFrame{ false };
            bool _frameCaptureTruncated{ false };
            bool _normalStop{ false };
            bool _userQuit{ false };
        };

        [[nodiscard]] U32 ProgressCount( const Runtime& state ) noexcept
        {
            return state._options._backend == Backend::NONE ? state._progress.tickCount() : state._progress.presentCount();
        }

        struct LoadPresentStats
        {
            U64 _count{ 0u };
            U64 _totalGapUS{ 0u };
            U64 _maxGapUS{ 0u };
            U64 _overBudget{ 0u };
            U64 _peakDeferredDeletions{ 0u };
            U64 _peakDeletionsWaitingOnUploads{ 0u };
            U64 _uploadBusyFrameEnds{ 0u };
            U64 _frameEnds{ 0u };
        };

        LoadPresentStats& LoadPresents() noexcept
        {
            static LoadPresentStats stats{};
            return stats;
        }

        Runtime& State() noexcept
        {
            static Runtime state{};
            return state;
        }

        [[nodiscard]] bool CheckedAddU64( U64& dst, const U64 add ) noexcept
        {
            if ( add > std::numeric_limits<U64>::max() - dst )
            {
                dst = std::numeric_limits<U64>::max();
                return false;
            }
            dst += add;
            return true;
        }

        [[noreturn]] void FailOutput() noexcept
        {
            std::fprintf( stderr, "Render smoke test could not write its diagnostic output.\n" );
            std::fflush( stderr );
            std::_Exit( IO_FAILURE_EXIT );
        }

        void Emit( const char* format, ... ) noexcept
        {
            AllocationTrackerSmokeAccess::ScopedUntracked untracked{};
            Runtime& state = State();
            std::lock_guard<std::mutex> lock( state._eventMutex );
            if ( state._events == nullptr )
            {
                FailOutput();
            }

            va_list args;
            va_start( args, format );
            const int written = std::vfprintf( state._events, format, args );
            va_end( args );
            if ( written < 0 || std::fputc( '\n', state._events ) == EOF || std::fflush( state._events ) != 0 )
            {
                FailOutput();
            }
        }

        [[nodiscard]] bool ParseCount( const std::string_view text, U32& countOut ) noexcept
        {
            if ( text.empty() )
            {
                return false;
            }

            U32 count = 0u;
            for ( const char digit : text )
            {
                if ( digit < '0' || digit > '9' )
                {
                    return false;
                }

                const U32 value = to_U32( digit - '0' );
                if ( count > ( MAX_TARGET_PRESENTS - value ) / 10u )
                {
                    return false;
                }
                count = count * 10u + value;
            }

            if ( count == 0u || count > MAX_TARGET_PRESENTS )
            {
                return false;
            }

            countOut = count;
            return true;
        }

        [[nodiscard]] bool IsValidRunID( const std::string_view id ) noexcept
        {
            if ( id.empty() || id.size() > 64u || id == "." || id == ".." )
            {
                return false;
            }

            for ( const char character : id )
            {
                if ( !( character >= 'a' && character <= 'z' ) &&
                     !( character >= 'A' && character <= 'Z' ) &&
                     !( character >= '0' && character <= '9' ) &&
                     character != '-' && character != '_' && character != '.' )
                {
                    return false;
                }
            }
            return true;
        }

        [[nodiscard]] bool ParseCaptureRange( const std::string_view text, FrameCaptureRange& rangeOut ) noexcept
        {
            const size_t separator = text.find( '-' );
            if ( separator == std::string_view::npos )
            {
                return false;
            }
            U32 first = 0u;
            U32 last = 0u;
            if ( !ParseCount( text.substr( 0u, separator ), first ) || !ParseCount( text.substr( separator + 1u ), last ) || first > last )
            {
                return false;
            }
            rangeOut._first = first;
            rangeOut._last = last;
            return true;
        }

        [[nodiscard]] bool ValidateCameraScriptName( const std::string_view value, std::string& errorOut )
        {
            if ( value.empty() || value.size() > Config::SmokeCapture::MAX_CAMERA_SCRIPT_PATH )
            {
                errorOut = "Invalid --smokeCameraScript value";
                return false;
            }
            if ( IsBuiltInCameraScript( value ) || value.ends_with( ".camtrack" ) )
            {
                return true;
            }
            errorOut = value.ends_with( ".luau" )
                     ? "--smokeCameraScript does not support Luau scripts yet; use a .camtrack file or a built-in name"
                     : "--smokeCameraScript expects a built-in name (orbit) or a .camtrack file";
            return false;
        }

        [[nodiscard]] bool ConsumePrefix( const std::string_view argument,
                                          const std::string_view prefix,
                                          std::string_view&      valueOut ) noexcept
        {
            if ( !argument.starts_with( prefix ) )
            {
                return false;
            }
            valueOut = argument.substr( prefix.size() );
            return true;
        }

        [[nodiscard]] bool ParseOnOffValue( const std::string_view value, bool& seenInOut, bool& valueOut ) noexcept
        {
            if ( seenInOut || ( value != "on" && value != "off" ) )
            {
                return false;
            }
            seenInOut = true;
            valueOut = value == "on";
            return true;
        }

        struct ParsedOptionState
        {
            bool _hasMode{ false };
            bool _sawOption{ false };
            bool _hasOutput{ false };
            bool _hasRunID{ false };
            bool _hasFrames{ false };
            bool _hasExpectedGPU{ false };
            bool _hasProject{ false };
            bool _hasScene{ false };
            bool _hasMaterialView{ false };
            bool _hasMidFrameAllocs{ false };
            bool _hasCameraScript{ false };
            bool _hasCameraStep{ false };
            bool _hasResetSimulation{ false };
            bool _hasCaptureEvery{ false };
            bool _hasCaptureRange{ false };
            bool _hasBestPractices{ false };
            bool _hasSyncValidation{ false };
            bool _hasSyncDebugOutput{ false };
            bool _incompatible{ false };
        };

        struct BoolFlagSpec
        {
            std::string_view _name;
            bool Options::*  _field;
        };

        constexpr std::array<BoolFlagSpec, 12u> BOOL_FLAG_SPECS
        {{
            { "--smokeDebugger",            &Options::_debugger            },
            { "--smokeWindowCapture",       &Options::_windowCapture       },
            { "--smokeSupervisorGate",      &Options::_supervisorGate      },
            { "--smokeRenderDocCapture",    &Options::_renderDocCapture    },
            { "--smokePipelineTrace",       &Options::_pipelineTrace       },
            { "--smokeEditorPaused",        &Options::_pausedEditor        },
            { "--smokePerfMode",            &Options::_perfMode            },
            { "--smokeGpuScopeTimings",     &Options::_gpuScopeTimings     },
            { "--smokeSerialViewRecording", &Options::_serialViewRecording },
            { "--smokeDisableBindingCache", &Options::_disableBindingCache },
            { "--smokeMusic",               &Options::_music               },
            { "--smokeFreezeSimulation",    &Options::_freezeSimulation    }
        }};

        [[nodiscard]] bool IsValidMaterialViewName( const std::string_view value )
        {
            return TypeUtil::StringToMaterialDebugFlag( value ) != MaterialDebugFlag::COUNT;
        }

        [[nodiscard]] bool ParseCountOption( const std::string_view value,
                                             bool&                  seenInOut,
                                             U32&                   valueOut,
                                             const char*            error,
                                             std::string&           errorOut )
        {
            U32 parsed = 0u;
            if ( seenInOut || !ParseCount( value, parsed ) )
            {
                errorOut = error;
                return false;
            }
            valueOut  = parsed;
            seenInOut = true;
            return true;
        }

        using ValidateStringFn = bool (*)( std::string_view );

        struct StringOptionSpec
        {
            std::string_view          _prefix;
            bool ParsedOptionState::* _seen;
            std::string Options::*    _field;
            ValidateStringFn          _validate;
            const char*               _error;
        };

        constexpr std::array<StringOptionSpec, 6u> STRING_OPTION_SPECS
        {{
            { "--smokeOutput=",       &ParsedOptionState::_hasOutput,       &Options::_outputDirectory, nullptr,                 "Duplicate --smokeOutput option"                  },
            { "--smokeRun=",          &ParsedOptionState::_hasRunID,        &Options::_runID,           nullptr,                 "Duplicate --smokeRun option"                     },
            { "--smokeExpectedGPU=",  &ParsedOptionState::_hasExpectedGPU,  &Options::_expectedGPU,     IsValidGPUUUID,          "Invalid or duplicate --smokeExpectedGPU option"  },
            { "--smokeProject=",      &ParsedOptionState::_hasProject,      &Options::_project,         IsValidContentName,      "Invalid or duplicate --smokeProject option"      },
            { "--smokeScene=",        &ParsedOptionState::_hasScene,        &Options::_scene,           IsValidContentName,      "Invalid or duplicate --smokeScene option"        },
            { "--smokeMaterialView=", &ParsedOptionState::_hasMaterialView, &Options::_materialView,    IsValidMaterialViewName, "Invalid or duplicate --smokeMaterialView option" }
        }};

        struct OnOffOptionSpec
        {
            std::string_view          _prefix;
            bool ParsedOptionState::* _seen;
            bool Options::*           _field;
            const char*               _error;
        };

        constexpr std::array<OnOffOptionSpec, 3u> ON_OFF_OPTION_SPECS
        {{
            { "--smokeBestPractices=",   &ParsedOptionState::_hasBestPractices,   &Options::_apiBestPractices,   "Invalid or duplicate --smokeBestPractices option (expected on or off)"   },
            { "--smokeSyncValidation=",  &ParsedOptionState::_hasSyncValidation,  &Options::_apiSyncValidation,  "Invalid or duplicate --smokeSyncValidation option (expected on or off)"  },
            { "--smokeSyncDebugOutput=", &ParsedOptionState::_hasSyncDebugOutput, &Options::_apiSyncDebugOutput, "Invalid or duplicate --smokeSyncDebugOutput option (expected on or off)" }
        }};

        [[nodiscard]] bool ParseBackendArgument( const std::string_view argument,
                                                 Options&               options,
                                                 ParsedOptionState&     state,
                                                 std::string&           errorOut,
                                                 bool&                  matchedOut )
        {
            std::string_view backend{};
            const bool frameworkMode = ConsumePrefix( argument, "--frameworkSmokeTest=", backend );
            if ( !frameworkMode &&
                 argument != "--frameworkSmokeTest" &&
                 argument != "--vulkanSmokeTest" &&
                 argument != "--openGLSmokeTest" )
            {
                matchedOut = false;
                return true;
            }

            matchedOut = true;
            if ( state._hasMode )
            {
                errorOut = "Only one render smoke backend can be selected";
                return false;
            }
            if ( argument == "--frameworkSmokeTest" )
            {
                errorOut = "--frameworkSmokeTest requires =Vulkan, =OpenGL or =None";
                return false;
            }

            if ( !frameworkMode )
            {
                backend = argument == "--vulkanSmokeTest" ? "Vulkan" : "OpenGL";
            }

            if ( backend == "Vulkan" )
            {
                options._backend = Backend::VULKAN;
            }
            else if ( backend == "OpenGL" )
            {
                options._backend = Backend::OPENGL;
            }
            else if ( backend == "None" )
            {
                options._backend = Backend::NONE;
            }
            else
            {
                errorOut = "Invalid --frameworkSmokeTest backend";
                return false;
            }

            state._hasMode = true;
            return true;
        }

        [[nodiscard]] bool ParseSingleArgument( const std::string_view argument,
                                                Options&               options,
                                                ParsedOptionState&     state,
                                                std::string&           errorOut )
        {
            bool matchedBackend = false;
            if ( !ParseBackendArgument( argument, options, state, errorOut, matchedBackend ) )
            {
                return false;
            }
            if ( matchedBackend )
            {
                return true;
            }

            for ( const BoolFlagSpec& spec : BOOL_FLAG_SPECS )
            {
                if ( argument == spec._name )
                {
                    state._sawOption = true;
                    bool& field = options.*( spec._field );
                    if ( field )
                    {
                        errorOut = "Duplicate " + std::string{ spec._name } + " option";
                        return false;
                    }
                    field = true;
                    return true;
                }
            }

            std::string_view value{};
            for ( const StringOptionSpec& spec : STRING_OPTION_SPECS )
            {
                if ( ConsumePrefix( argument, spec._prefix, value ) )
                {
                    state._sawOption = true;
                    bool& seen = state.*( spec._seen );
                    if ( seen || ( spec._validate != nullptr && !spec._validate( value ) ) )
                    {
                        errorOut = spec._error;
                        return false;
                    }
                    options.*( spec._field ) = value;
                    seen = true;
                    return true;
                }
            }

            for ( const OnOffOptionSpec& spec : ON_OFF_OPTION_SPECS )
            {
                if ( ConsumePrefix( argument, spec._prefix, value ) )
                {
                    state._sawOption = true;
                    if ( !ParseOnOffValue( value, state.*( spec._seen ), options.*( spec._field ) ) )
                    {
                        errorOut = spec._error;
                        return false;
                    }
                    return true;
                }
            }

            if ( ConsumePrefix( argument, "--smokeFrames=", value ) )
            {
                state._sawOption = true;
                return ParseCountOption( value,
                                         state._hasFrames,
                                         options._targetPresents,
                                         "Invalid or duplicate --smokeFrames option",
                                         errorOut );
            }
            if ( ConsumePrefix( argument, "--smokeMSAASamples=", value ) )
            {
                state._sawOption = true;
                U32 samples = 0u;
                if ( options._msaaSamples != MSAA_SAMPLES_FROM_CONFIG ||
                     ( value != "0" && !ParseCount( value, samples ) ) ||
                     !IsValidMSAASampleCount( samples ) )
                {
                    errorOut = "Invalid or duplicate --smokeMSAASamples option (expected 0, 2, 4, 8 or 16)";
                    return false;
                }
                options._msaaSamples = to_U8( samples );
                return true;
            }
            if ( ConsumePrefix( argument, "--smokeParallaxQuality=", value ) )
            {
                state._sawOption = true;
                if ( options._parallaxQuality != PARALLAX_QUALITY_FROM_CONFIG ||
                     ( value != "0" && value != "1" && value != "2" ) )
                {
                    errorOut = "Invalid or duplicate --smokeParallaxQuality option (expected 0, 1 or 2)";
                    return false;
                }
                options._parallaxQuality = to_U8( value.front() - '0' );
                return true;
            }
            if ( ConsumePrefix( argument, "--smokeLogicalCores=", value ) )
            {
                state._sawOption = true;
                U32 logicalCores = 0u;
                if ( options._logicalCores != 0u ||
                     !ParseCount( value, logicalCores ) ||
                     logicalCores == 0u || logicalCores > MAX_LOGICAL_CORES )
                {
                    errorOut = "Invalid or duplicate --smokeLogicalCores option (expected 1 to 64)";
                    return false;
                }
                options._logicalCores = to_U8( logicalCores );
                return true;
            }
            if ( argument == "--smokeMidFrameAllocs" || ConsumePrefix( argument, "--smokeMidFrameAllocs=", value ) )
            {
                state._sawOption = true;
                if ( state._hasMidFrameAllocs || argument == "--smokeMidFrameAllocs" )
                {
                    errorOut = "Invalid or duplicate --smokeMidFrameAllocs option";
                    return false;
                }
                if ( value == "report" )
                {
                    options._midFrameAllocs = MidFrameAllocMode::REPORT;
                }
                else if ( value == "gate" )
                {
                    options._midFrameAllocs = MidFrameAllocMode::GATE;
                }
                else
                {
                    errorOut = "Invalid --smokeMidFrameAllocs mode; expected report or gate";
                    return false;
                }
                state._hasMidFrameAllocs = true;
                return true;
            }
            if ( ConsumePrefix( argument, "--smokeCameraScript=", value ) )
            {
                state._sawOption = true;
                if ( state._hasCameraScript )
                {
                    errorOut = "Duplicate --smokeCameraScript option";
                    return false;
                }
                if ( !ValidateCameraScriptName( value, errorOut ) )
                {
                    return false;
                }
                options._cameraScript = value;
                state._hasCameraScript = true;
                return true;
            }
            if ( ConsumePrefix( argument, "--smokeCameraStepUS=", value ) )
            {
                state._sawOption = true;
                U32 stepUS = 0u;
                if ( state._hasCameraStep ||
                     !ParseCount( value, stepUS ) ||
                     stepUS > Config::SmokeCapture::MAX_CAMERA_STEP_US )
                {
                    errorOut = "Invalid or duplicate --smokeCameraStepUS option";
                    return false;
                }
                options._cameraStepUS = stepUS;
                state._hasCameraStep = true;
                return true;
            }
            if ( ConsumePrefix( argument, "--smokeResetSimulationAt=", value ) )
            {
                state._sawOption = true;
                return ParseCountOption( value,
                                         state._hasResetSimulation,
                                         options._resetSimulationAtPresent,
                                         "Invalid or duplicate --smokeResetSimulationAt option",
                                         errorOut );
            }
            if ( argument.starts_with( "--smokeFixedCaptureStep" ) )
            {
                state._sawOption = true;
                if ( options._fixedCaptureStep || argument != "--smokeFixedCaptureStep" )
                {
                    errorOut = "Invalid or duplicate --smokeFixedCaptureStep flag";
                    return false;
                }
                options._fixedCaptureStep = true;
                return true;
            }
            if ( ConsumePrefix( argument, "--smokeCaptureEvery=", value ) )
            {
                state._sawOption = true;
                return ParseCountOption( value,
                                         state._hasCaptureEvery,
                                         options._frameCapture._every,
                                         "Invalid or duplicate --smokeCaptureEvery option",
                                         errorOut );
            }
            if ( ConsumePrefix( argument, "--smokeCaptureRange=", value ) )
            {
                state._sawOption = true;
                if ( state._hasCaptureRange || !ParseCaptureRange( value, options._frameCapture ) )
                {
                    errorOut = "Invalid or duplicate --smokeCaptureRange option; expected <first>-<last>";
                    return false;
                }
                state._hasCaptureRange = true;
                return true;
            }

            if ( Util::MatchCommandLineArgument( argument, "disableRenderAPIDebugging" )._kind == Util::CommandLineArgumentKind::FLAG ||
                 Util::MatchCommandLineArgument( argument, "disableEditor" )._kind == Util::CommandLineArgumentKind::FLAG )
            {
                state._incompatible = true;
            }
            return true;
        }

        [[nodiscard]] bool ValidateNoneBackendOptions( Options& options, const ParsedOptionState& state, std::string& errorOut )
        {
            const std::array<std::pair<bool, const char*>, 22u> needsPictures
            {{
                { options._windowCapture,                            "--smokeWindowCapture"       },
                { options._renderDocCapture,                         "--smokeRenderDocCapture"    },
                { options._pipelineTrace,                            "--smokePipelineTrace"       },
                { options._perfMode,                                 "--smokePerfMode"            },
                { options._gpuScopeTimings,                          "--smokeGpuScopeTimings"     },
                { options._serialViewRecording,                      "--smokeSerialViewRecording" },
                { options._disableBindingCache,                      "--smokeDisableBindingCache" },
                { options._pausedEditor,                             "--smokeEditorPaused"        },
                { options._freezeSimulation,                         "--smokeFreezeSimulation"    },
                { options._fixedCaptureStep,                         "--smokeFixedCaptureStep"    },
                { options._resetSimulationAtPresent != 0u,           "--smokeResetSimulationAt"   },
                { options._msaaSamples != MSAA_SAMPLES_FROM_CONFIG,  "--smokeMSAASamples"         },
                { options._parallaxQuality != PARALLAX_QUALITY_FROM_CONFIG, "--smokeParallaxQuality" },
                { options._midFrameAllocs != MidFrameAllocMode::OFF, "--smokeMidFrameAllocs"      },
                { state._hasExpectedGPU,                             "--smokeExpectedGPU"         },
                { state._hasMaterialView,                            "--smokeMaterialView"        },
                { state._hasCameraScript || state._hasCameraStep,    "--smokeCameraScript"        },
                { state._hasCaptureEvery,                            "--smokeCaptureEvery"        },
                { state._hasCaptureRange,                            "--smokeCaptureRange"        },
                { state._hasBestPractices,                           "--smokeBestPractices"       },
                { state._hasSyncValidation,                          "--smokeSyncValidation"      },
                { state._hasSyncDebugOutput,                         "--smokeSyncDebugOutput"     }
            }};
            for ( const auto& [requested, name] : needsPictures )
            {
                if ( requested )
                {
                    errorOut = std::string{ name } + " needs pictures, a graphics card or a paused simulation; the None backend only runs simulation ticks";
                    return false;
                }
            }
            options._apiBestPractices = false;
            return true;
        }

        [[nodiscard]] bool ValidateCaptureOptions( Options& options, const ParsedOptionState& state, std::string& errorOut )
        {
            if ( options._fixedCaptureStep )
            {
                if ( !state._hasCaptureEvery && !state._hasCaptureRange )
                {
                    errorOut = "--smokeFixedCaptureStep requires --smokeCaptureEvery or --smokeCaptureRange";
                    return false;
                }
                if ( options._freezeSimulation || options._pausedEditor || state._hasCameraStep )
                {
                    errorOut = "--smokeFixedCaptureStep sets the camera step to one simulation tick and cannot be combined with "
                               "--smokeCameraStepUS, --smokeFreezeSimulation or --smokeEditorPaused";
                    return false;
                }
                options._cameraStepUS = FIXED_UPDATE_RATE_US;
            }

            if ( state._hasCameraStep && !state._hasCameraScript )
            {
                errorOut = "--smokeCameraStepUS requires --smokeCameraScript";
                return false;
            }

            if ( state._hasCameraScript && options._midFrameAllocs == MidFrameAllocMode::GATE )
            {
                errorOut = "--smokeCameraScript cannot be combined with --smokeMidFrameAllocs=gate";
                return false;
            }

            if ( state._hasResetSimulation )
            {
                if ( options._resetSimulationAtPresent == 0u ||
                     options._resetSimulationAtPresent >= options._targetPresents )
                {
                    errorOut = "--smokeResetSimulationAt must be greater than 0 and less than --smokeFrames";
                    return false;
                }
                if ( options._pausedEditor )
                {
                    errorOut = "--smokeResetSimulationAt cannot be combined with --smokeEditorPaused";
                    return false;
                }
                // The reset restores the player camera, so the script's timeline and the capture metadata would stop matching the image
                if ( state._hasCameraScript )
                {
                    errorOut = "--smokeResetSimulationAt cannot be combined with --smokeCameraScript";
                    return false;
                }
                // Reset zeroes scene time, while the fixed capture clock still follows the present count
                if ( options._fixedCaptureStep )
                {
                    errorOut = "--smokeResetSimulationAt cannot be combined with --smokeFixedCaptureStep";
                    return false;
                }
            }

            if ( state._hasCaptureEvery || state._hasCaptureRange )
            {
                FrameCaptureRange& range = options._frameCapture;
                if ( !state._hasCaptureEvery )
                {
                    range._every = 1u;
                }
                if ( !state._hasCaptureRange )
                {
                    range._first = 1u;
                    range._last = options._targetPresents;
                }
                if ( range._last > options._targetPresents )
                {
                    errorOut = "--smokeCaptureRange must end at or before --smokeFrames";
                    return false;
                }
                const U32 captureCount = FrameCaptureCount( range );
                if ( captureCount == 0u || captureCount > Config::SmokeCapture::MAX_FRAMES )
                {
                    errorOut = "Frame capture options must select between 1 and " + std::to_string( Config::SmokeCapture::MAX_FRAMES ) + " presents";
                    return false;
                }
                if ( options._perfMode || options._midFrameAllocs != MidFrameAllocMode::OFF )
                {
                    errorOut = "Frame captures cannot be combined with --smokePerfMode or --smokeMidFrameAllocs";
                    return false;
                }
            }

            return true;
        }

        [[nodiscard]] bool ValidateParsedOptions( Options& options, const ParsedOptionState& state, std::string& errorOut )
        {
            if ( state._hasScene && !state._hasProject )
            {
                errorOut = "--smokeScene requires --smokeProject";
                return false;
            }

            if ( options._backend == Backend::NONE && !ValidateNoneBackendOptions( options, state, errorOut ) )
            {
                return false;
            }

            if ( options._renderDocCapture && ( options._backend != Backend::VULKAN || !options._supervisorGate ) )
            {
                errorOut = "--smokeRenderDocCapture requires Vulkan and the supervisor gate";
                return false;
            }

            if ( options._pipelineTrace && options._backend != Backend::VULKAN )
            {
                errorOut = "--smokePipelineTrace requires Vulkan";
                return false;
            }

            if ( options._perfMode && ( options._pipelineTrace || options._renderDocCapture || options._debugger ) )
            {
                errorOut = "--smokePerfMode cannot be combined with pipeline tracing, RenderDoc capture or the debugger";
                return false;
            }

            if ( options._gpuScopeTimings && !options._perfMode )
            {
                errorOut = "--smokeGpuScopeTimings requires --smokePerfMode";
                return false;
            }

            if ( options._disableBindingCache && !options._perfMode )
            {
                errorOut = "--smokeDisableBindingCache requires --smokePerfMode";
                return false;
            }

            if ( options._logicalCores != 0u && !options._perfMode )
            {
                errorOut = "--smokeLogicalCores requires --smokePerfMode";
                return false;
            }

            if ( options._perfMode && ( state._hasBestPractices || state._hasSyncValidation || state._hasSyncDebugOutput ) )
            {
                errorOut = "--smokePerfMode disables render API validation and cannot be combined with "
                           "--smokeBestPractices, --smokeSyncValidation or --smokeSyncDebugOutput";
                return false;
            }

            if ( state._hasSyncValidation && options._backend != Backend::VULKAN )
            {
                errorOut = "--smokeSyncValidation requires Vulkan";
                return false;
            }

            if ( state._hasSyncDebugOutput && options._backend != Backend::OPENGL )
            {
                errorOut = "--smokeSyncDebugOutput requires OpenGL";
                return false;
            }

            if ( options._perfMode )
            {
                options._apiBestPractices = false;
                options._apiSyncValidation = false;
                options._apiSyncDebugOutput = false;
            }
            if ( options._backend != Backend::VULKAN )
            {
                options._apiSyncValidation = false;
            }
            if ( options._backend != Backend::OPENGL )
            {
                options._apiSyncDebugOutput = false;
            }

            if ( options._midFrameAllocs != MidFrameAllocMode::OFF )
            {
#if !DVD_ALLOCATION_TRACKING
                errorOut = "--smokeMidFrameAllocs requires an instrumented (Debug or Profile) build";
                return false;
#else
                if ( options._targetPresents <= Config::AllocationTracking::SMOKE_WARMUP_PRESENTS )
                {
                    errorOut = "--smokeMidFrameAllocs requires --smokeFrames greater than the warmup present count";
                    return false;
                }

                if ( options._midFrameAllocs == MidFrameAllocMode::GATE )
                {
                    if ( !Memory::HasGlobalNewObserver() )
                    {
                        errorOut = "--smokeMidFrameAllocs=gate requires the global operator new observer";
                        return false;
                    }

                    if ( options._renderDocCapture ||
                         options._pipelineTrace ||
                         options._perfMode ||
                         options._pausedEditor ||
                         !options._materialView.empty() ||
                         options._serialViewRecording )
                    {
                        errorOut = "--smokeMidFrameAllocs=gate cannot be combined with RenderDoc capture, pipeline tracing, "
                                   "perf mode, paused editor, material view, or serial view recording";
                        return false;
                    }
                }
#endif
            }

            if ( !ValidateCaptureOptions( options, state, errorOut ) )
            {
                return false;
            }

            if ( state._incompatible || !state._hasOutput || options._outputDirectory.empty() || !state._hasRunID || !IsValidRunID( options._runID ) ||
                 ( options._backend == Backend::OPENGL ) != state._hasExpectedGPU )
            {
                errorOut = "The render smoke test requires an output directory, a valid run ID, API debugging, the editor, "
                           "and an expected GPU UUID for OpenGL";
                return false;
            }

            return true;
        }

        [[nodiscard]] bool SaveReadback( const ResourcePath& path, const ImageReadbackData& image )
        {
            return !image._data.empty() &&
                   ImageTools::SaveImage( path,                               //filename
                                          image._width,                       //width
                                          image._height,                      //height
                                          image._numComponents,               //numberOfComponents
                                          image._bpp,                         //bytesPerPixel
                                          image._sourceIsBGR,                 //sourceIsBGR
                                          image._data.data(),                 //imageData
                                          ImageTools::SaveImageFormat::PNG ); //format
        }
    }

    ParseResult ParseOptions( const std::span<const std::string_view> arguments, Options& optionsOut, std::string& errorOut,
                              const StartupCompatibility compatibility )
    {
        Options options{};
        ParsedOptionState state{};
        state._incompatible = compatibility._disableRenderAPIDebugging || compatibility._disableEditor;

        for ( const std::string_view argument : arguments )
        {
            if ( !ParseSingleArgument( argument, options, state, errorOut ) )
            {
                return ParseResult::ERROR;
            }
        }

        if ( !state._hasMode )
        {
            if ( state._sawOption )
            {
                errorOut = "Smoke options require a render smoke backend";
                return ParseResult::ERROR;
            }
            return ParseResult::DISABLED;
        }

        if ( !ValidateParsedOptions( options, state, errorOut ) )
        {
            return ParseResult::ERROR;
        }

        optionsOut = MOV( options );
        errorOut.clear();
        return ParseResult::ENABLED;
    }

    SupervisorGateResult WaitForSupervisorGate( const std::string& outputDirectory, const U32 timeoutMilliseconds ) noexcept
    {
        const ResourcePath gate = ResourcePath{ outputDirectory } / "supervisor.ready";
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds{ timeoutMilliseconds };
        do
        {
            FileSystemEntryType gateType = FileSystemEntryType::NONE;
            if ( getEntryType( gate, gateType ) != FileError::NONE )
            {
                return SupervisorGateResult::INVALID;
            }
            if ( gateType != FileSystemEntryType::NONE )
            {
                return gateType == FileSystemEntryType::FILE ? SupervisorGateResult::RELEASED : SupervisorGateResult::INVALID;
            }
            if ( std::chrono::steady_clock::now() >= deadline )
            {
                break;
            }
            std::this_thread::sleep_for( std::chrono::milliseconds{ 25 } );
        } while ( true );
        return SupervisorGateResult::TIMED_OUT;
    }

    Progress::Progress( const U32 targetPresents, const bool requireWindowCapture ) noexcept
        : _targetPresents( targetPresents )
        , _requireWindowCapture( requireWindowCapture )
    {
    }

    void Progress::reset( const U32 targetPresents, const bool requireWindowCapture ) noexcept
    {
        _targetPresents          = targetPresents;
        _requireWindowCapture    = requireWindowCapture;
        _simulationResetConsumed = false;
        _countTicks              = false;
        _presentCount.store( 0u );
        _tickCount.store( 0u );
        _sceneReady.store( false );
        _sceneFrame.store( false );
        _viewPending.store( false );
        _captureStarted.store( false );
        _captureComplete.store( false );
        _windowCaptureComplete.store( false );
        _failed.store( false );
    }

    void Progress::resetForTicks( const U32 targetTicks ) noexcept
    {
        reset( targetTicks );
        _countTicks = true;
    }

    bool Progress::consumeSimulationReset( const U32 atPresent ) noexcept
    {
        if ( atPresent == 0u || _simulationResetConsumed || presentCount() < atPresent )
        {
            return false;
        }

        _simulationResetConsumed = true;
        return true;
    }

    void Progress::markSceneReady() noexcept
    {
        _sceneReady.store( true, std::memory_order_release );
    }

    void Progress::beginFrame() noexcept
    {
        _sceneFrame.store( false, std::memory_order_release );
        _viewPending.store( false, std::memory_order_release );
    }

    void Progress::markViewPending() noexcept
    {
        _viewPending.store( true, std::memory_order_release );
    }

    void Progress::markSceneFrame() noexcept
    {
        if ( _sceneReady.load( std::memory_order_acquire ) )
        {
            _sceneFrame.store( true, std::memory_order_release );
        }
    }

    bool Progress::recordPresent( const bool mainWindow, const bool successful, const bool recreating ) noexcept
    {
        if ( !mainWindow )
        {
            return false;
        }
        const bool sceneFrame = _sceneFrame.exchange( false, std::memory_order_acq_rel );
        if ( _failed.load( std::memory_order_acquire ) ||
             !IsEligiblePresent( _sceneReady.load( std::memory_order_acquire ), sceneFrame, mainWindow, successful, recreating ) )
        {
            return false;
        }
        _presentCount.fetch_add( 1u, std::memory_order_relaxed );
        return true;
    }

    bool Progress::recordTick( const bool simulationFrozen ) noexcept
    {
        if ( !_countTicks || simulationFrozen || _failed.load( std::memory_order_acquire ) || !_sceneReady.load( std::memory_order_acquire ) )
        {
            return false;
        }
        _tickCount.fetch_add( 1u, std::memory_order_relaxed );
        return true;
    }

    bool Progress::tryBeginCapture( const bool requireSceneFrame ) noexcept
    {
        if ( _failed.load( std::memory_order_acquire ) ||
             !_sceneReady.load( std::memory_order_acquire ) ||
             ( requireSceneFrame && !_sceneFrame.load( std::memory_order_acquire ) ) ||
             _viewPending.load( std::memory_order_acquire ) ||
             presentCount() < _targetPresents )
        {
            return false;
        }

        bool expected = false;
        return _captureStarted.compare_exchange_strong( expected, true, std::memory_order_acq_rel );
    }

    void Progress::finishCapture( const bool successful ) noexcept
    {
        if ( successful && _captureStarted.load( std::memory_order_acquire ) )
        {
            _captureComplete.store( true, std::memory_order_release );
        }
        else
        {
            fail();
        }
    }

    bool Progress::awaitingWindowCapture() const noexcept
    {
        return _requireWindowCapture &&
               !_failed.load( std::memory_order_acquire ) &&
               _captureComplete.load( std::memory_order_acquire ) &&
               !_windowCaptureComplete.load( std::memory_order_acquire );
    }

    void Progress::finishWindowCapture( const bool successful ) noexcept
    {
        if ( successful && awaitingWindowCapture() )
        {
            _windowCaptureComplete.store( true, std::memory_order_release );
        }
        else
        {
            fail();
        }
    }

    void Progress::fail() noexcept
    {
        _failed.store( true, std::memory_order_release );
    }

    U32 Progress::presentCount() const noexcept
    {
        return _presentCount.load( std::memory_order_relaxed );
    }

    U32 Progress::tickCount() const noexcept
    {
        return _tickCount.load( std::memory_order_relaxed );
    }

    bool Progress::sceneReady() const noexcept
    {
        return _sceneReady.load( std::memory_order_acquire );
    }

    void MidFrameAllocReducer::reset( const MidFrameAllocMode mode, const U32 warmupPresents, const U32 targetPresents ) noexcept
    {
        _mode = mode;
        _warmupPresents = warmupPresents;
        _targetPresents = targetPresents;
        _expectedNextPresent = warmupPresents;
        _windowEntered = false;
        _warmupCaptureGen = 0u;
        _optickCaptureDetected = false;
        _coverageFailure = nullptr;
        _measuredFrames = 0u;
        _measuredPresents = 0u;
        _fixedStepsTotal = 0u;
        _minimizedFrames = 0u;
        _disallowedCountTotal = 0u;
        _disallowedCountMax = 0u;
        _disallowedBytesTotal = 0u;
        _disallowedBytesMax = 0u;
        _disallowedPeakRequestMax = 0u;
        _allowedCountTotal = 0u;
        _allowedCountMax = 0u;
        _allowedBytesTotal = 0u;
        _allowedBytesMax = 0u;
        _allowedPeakRequestMax = 0u;
        _allowedByReason = {};
        _originTotals = {};
        _phaseTotals = {};
        _externalTotals = {};
        _unticketedWaits = 0u;
        _lateAdmissions = 0u;
        _firstOffendingEpoch = 0u;
        _firstOffendingPresent = 0u;
    }

    void MidFrameAllocReducer::latchCoverageFailure( const char* reason ) noexcept
    {
        if ( _coverageFailure == nullptr && reason != nullptr )
        {
            _coverageFailure = reason;
        }
    }

    void MidFrameAllocReducer::markWindowStart( const bool optickCaptureActive, const U64 optickCaptureGeneration ) noexcept
    {
        if ( !_windowEntered )
        {
            _windowEntered = true;
            _warmupCaptureGen = optickCaptureGeneration;
            if ( optickCaptureActive )
            {
                _optickCaptureDetected = true;
            }
        }
    }

    void MidFrameAllocReducer::checkOptickCapture( const bool optickCaptureActive, const U64 optickCaptureGeneration ) noexcept
    {
        if ( !_windowEntered )
        {
            _windowEntered = true;
            _warmupCaptureGen = optickCaptureGeneration;
        }
        if ( optickCaptureActive || optickCaptureGeneration != _warmupCaptureGen )
        {
            _optickCaptureDetected = true;
        }
    }

    void MidFrameAllocReducer::checkPresentProgression( const U32 presentsBefore, const U32 presentsAfter ) noexcept
    {
        if ( presentsBefore < _warmupPresents || presentsBefore >= _targetPresents )
        {
            latchCoverageFailure( "out_of_window" );
        }
        if ( presentsBefore != _expectedNextPresent )
        {
            latchCoverageFailure( presentsBefore > _expectedNextPresent ? "present_gap" : "out_of_order_present" );
        }
        if ( presentsAfter < presentsBefore || ( presentsAfter - presentsBefore ) > 1u )
        {
            latchCoverageFailure( "invalid_present_delta" );
        }
        else
        {
            _expectedNextPresent = presentsAfter;
        }
    }

    void MidFrameAllocReducer::recordSample( const Memory::FrameAllocationSnapshot& snapshot,
                                             const U32 presentsBefore,
                                             const U32 presentsAfter,
                                             const bool optickCaptureActive,
                                             const U64 optickCaptureGeneration ) noexcept
    {
        checkOptickCapture( optickCaptureActive, optickCaptureGeneration );
        checkPresentProgression( presentsBefore, presentsAfter );

        if ( !CheckedAddU64( _measuredFrames, 1u ) )
        {
            latchCoverageFailure( "reducer_overflow" );
        }
        if ( presentsAfter == presentsBefore + 1u )
        {
            if ( !CheckedAddU64( _measuredPresents, 1u ) )
            {
                latchCoverageFailure( "reducer_overflow" );
            }
        }

        if ( !CheckedAddU64( _fixedStepsTotal, snapshot._fixedSteps ) )
        {
            latchCoverageFailure( "reducer_overflow" );
        }

        if ( !snapshot._valid )
        {
            latchCoverageFailure( Memory::CoverageFailureToken( snapshot._failureFlags ) );
        }

        const Memory::AllocationBucket allowedTotal = snapshot.totalAllowed();

        bool overflowed = false;
        overflowed |= !CheckedAddU64( _disallowedCountTotal, snapshot._disallowed._count );
        overflowed |= !CheckedAddU64( _disallowedBytesTotal, snapshot._disallowed._bytes );
        overflowed |= !CheckedAddU64( _allowedCountTotal, allowedTotal._count );
        overflowed |= !CheckedAddU64( _allowedBytesTotal, allowedTotal._bytes );
        overflowed |= !CheckedAddU64( _unticketedWaits, snapshot._unticketedWaits );
        overflowed |= !CheckedAddU64( _lateAdmissions, snapshot._lateAdmissions );

        _disallowedCountMax = std::max( _disallowedCountMax, snapshot._disallowed._count );
        _disallowedBytesMax = std::max( _disallowedBytesMax, snapshot._disallowed._bytes );
        _disallowedPeakRequestMax = std::max( _disallowedPeakRequestMax, snapshot._disallowed._peakRequest );
        _allowedCountMax = std::max( _allowedCountMax, allowedTotal._count );
        _allowedBytesMax = std::max( _allowedBytesMax, allowedTotal._bytes );
        _allowedPeakRequestMax = std::max( _allowedPeakRequestMax, allowedTotal._peakRequest );

        for ( size_t i = 0u; i < _allowedByReason.size(); ++i )
        {
            overflowed |= !CheckedAddU64( _allowedByReason[i]._count, snapshot._allowed[i]._count );
            overflowed |= !CheckedAddU64( _allowedByReason[i]._bytes, snapshot._allowed[i]._bytes );
            _allowedByReason[i]._peakRequest = std::max( _allowedByReason[i]._peakRequest, snapshot._allowed[i]._peakRequest );
        }
        for ( size_t i = 0u; i < _originTotals.size(); ++i )
        {
            overflowed |= !CheckedAddU64( _originTotals[i], snapshot._originCounts[i] );
        }
        for ( const Memory::AllocationTagBucket& tag : snapshot._tagBuckets )
        {
            const size_t phase = tag._tagId < _phaseTotals.size()
                               ? tag._tagId
                               : to_base( Memory::AllocationPhase::UNATTRIBUTED );
            overflowed |= !CheckedAddU64( _phaseTotals[phase]._count, tag._count );
            overflowed |= !CheckedAddU64( _phaseTotals[phase]._bytes, tag._bytes );
        }
        auto& unattributed = _phaseTotals[to_base( Memory::AllocationPhase::UNATTRIBUTED )];
        overflowed |= !CheckedAddU64( unattributed._count, snapshot._tagOverflow._count );
        overflowed |= !CheckedAddU64( unattributed._bytes, snapshot._tagOverflow._bytes );
        for ( size_t i = 0u; i < _externalTotals.size(); ++i )
        {
            overflowed |= !CheckedAddU64( _externalTotals[i]._count, snapshot._external[i]._count );
            overflowed |= !CheckedAddU64( _externalTotals[i]._bytes, snapshot._external[i]._bytes );
            _externalTotals[i]._peakRequest = std::max( _externalTotals[i]._peakRequest, snapshot._external[i]._peakRequest );
        }

        if ( overflowed )
        {
            latchCoverageFailure( "reducer_overflow" );
        }

        if ( _firstOffendingEpoch == 0u && ( snapshot._disallowed._count > 0u || allowedTotal._count > 0u ) )
        {
            _firstOffendingEpoch = snapshot._epoch;
            _firstOffendingPresent = presentsBefore + 1u;
        }
    }

    void MidFrameAllocReducer::recordUnarmedLoop( const U32 presentsBefore,
                                                  const U32 presentsAfter,
                                                  const bool frameStartedOk,
                                                  const bool wasMinimized,
                                                  const bool optickCaptureActive,
                                                  const U64 optickCaptureGeneration ) noexcept
    {
        checkOptickCapture( optickCaptureActive, optickCaptureGeneration );
        checkPresentProgression( presentsBefore, presentsAfter );

        if ( presentsAfter != presentsBefore )
        {
            latchCoverageFailure( "unarmed_present" );
        }
        else if ( wasMinimized && frameStartedOk )
        {
            if ( !CheckedAddU64( _minimizedFrames, 1u ) )
            {
                latchCoverageFailure( "reducer_overflow" );
            }
        }
        else if ( !frameStartedOk )
        {
            latchCoverageFailure( "frame_started_failed" );
        }
        else
        {
            latchCoverageFailure( "unarmed_loop" );
        }
    }

    MidFrameAllocSummary MidFrameAllocReducer::finalize( const bool renderSuccess,
                                                         const bool optickCaptureActive,
                                                         const U64 optickCaptureGeneration,
                                                         const bool hasGlobalNewObserver ) const noexcept
    {
        MidFrameAllocSummary summary{};
        summary._mode = _mode;
        summary._warmupPresents = _warmupPresents;
        summary._targetPresents = _targetPresents;
        summary._measuredFrames = _measuredFrames;
        summary._measuredPresents = _measuredPresents;
        summary._fixedStepsTotal = _fixedStepsTotal;
        summary._minimizedFrames = _minimizedFrames;
        summary._disallowedCountTotal = _disallowedCountTotal;
        summary._disallowedCountMax = _disallowedCountMax;
        summary._disallowedBytesTotal = _disallowedBytesTotal;
        summary._disallowedBytesMax = _disallowedBytesMax;
        summary._disallowedPeakRequestMax = _disallowedPeakRequestMax;
        summary._allowedCountTotal = _allowedCountTotal;
        summary._allowedCountMax = _allowedCountMax;
        summary._allowedBytesTotal = _allowedBytesTotal;
        summary._allowedBytesMax = _allowedBytesMax;
        summary._allowedPeakRequestMax = _allowedPeakRequestMax;
        summary._allowedByReason = _allowedByReason;
        summary._originTotals = _originTotals;
        summary._phaseTotals = _phaseTotals;
        summary._externalTotals = _externalTotals;
        summary._unticketedWaits = _unticketedWaits;
        summary._lateAdmissions = _lateAdmissions;
        summary._firstOffendingEpoch = _firstOffendingEpoch;
        summary._firstOffendingPresent = _firstOffendingPresent;
        summary._hasGlobalNewObserver = hasGlobalNewObserver;

        const bool optickDetected = _optickCaptureDetected ||
                                    optickCaptureActive ||
                                    ( _windowEntered && optickCaptureGeneration != _warmupCaptureGen );
        summary._optickCaptureDetected = optickDetected;
        summary._renderOutcome = renderSuccess ? "success" : "failed";

        const U64 expectedPresents = _targetPresents > _warmupPresents
                                         ? static_cast<U64>( _targetPresents - _warmupPresents )
                                         : 0u;

        const char* coverageFailure = _coverageFailure;
        if ( _mode == MidFrameAllocMode::GATE && !hasGlobalNewObserver && coverageFailure == nullptr )
        {
            coverageFailure = "missing_global_observer";
        }
        if ( _mode == MidFrameAllocMode::GATE && optickDetected && coverageFailure == nullptr )
        {
            coverageFailure = "optick_capture_active";
        }
        if ( coverageFailure == nullptr && _measuredFrames == 0u )
        {
            coverageFailure = "zero_measured_frames";
        }
        if ( coverageFailure == nullptr && _measuredPresents != expectedPresents )
        {
            coverageFailure = "incomplete_presents";
        }
        if ( coverageFailure == nullptr && _measuredFrames < _measuredPresents )
        {
            coverageFailure = "frame_present_mismatch";
        }
        if ( coverageFailure == nullptr && _unticketedWaits > 0u )
        {
            coverageFailure = "unticketed_join";
        }
        if ( coverageFailure == nullptr && _lateAdmissions > 0u )
        {
            coverageFailure = "late_admission";
        }
        if ( coverageFailure == nullptr && _mode == MidFrameAllocMode::GATE && _fixedStepsTotal == 0u )
        {
            coverageFailure = "zero_fixed_steps";
        }

        summary._coverageOk = ( coverageFailure == nullptr );
        summary._budgetOk = ( _disallowedCountTotal == 0u &&
                              _disallowedBytesTotal == 0u &&
                              _allowedCountTotal == 0u &&
                              _allowedBytesTotal == 0u );

        if ( !summary._coverageOk )
        {
            summary._failureReason = coverageFailure;
            summary._allocOutcome = "mid_frame_alloc_coverage";
        }
        else if ( _mode == MidFrameAllocMode::REPORT )
        {
            summary._failureReason = "none";
            summary._allocOutcome = "report_ok";
        }
        else if ( summary._budgetOk )
        {
            summary._failureReason = "none";
            summary._allocOutcome = "gate_pass";
        }
        else
        {
            summary._failureReason = "mid_frame_alloc_budget";
            summary._allocOutcome = "mid_frame_alloc_budget";
        }

        return summary;
    }

    std::string FormatMidFrameAllocRecord( const Options& options,
                                           const MidFrameAllocSummary& summary,
                                           const bool multiLineResultFile )
    {
        std::string allowedReasons;
        for ( size_t i = 1u; i < summary._allowedByReason.size(); ++i )
        {
            if ( summary._allowedByReason[i]._count == 0u && summary._allowedByReason[i]._bytes == 0u )
            {
                continue;
            }
            if ( !allowedReasons.empty() )
            {
                allowedReasons.push_back( ',' );
            }
            if ( i < to_base( Memory::AllowReason::COUNT ) )
            {
                allowedReasons += Memory::AllowReasonName( static_cast<Memory::AllowReason>( i ) );
            }
            else
            {
                allowedReasons += "reason_";
                allowedReasons += std::to_string( i );
            }
            allowedReasons.push_back( ':' );
            allowedReasons += std::to_string( summary._allowedByReason[i]._count );
            allowedReasons.push_back( ':' );
            allowedReasons += std::to_string( summary._allowedByReason[i]._bytes );
        }
        if ( allowedReasons.empty() )
        {
            allowedReasons = "none";
        }

        const char sep = multiLineResultFile ? '\n' : ' ';
        std::string out;
        out.reserve( 1024u );
        if ( !multiLineResultFile )
        {
            out += "MID_FRAME_ALLOC ";
        }

        auto appendStr = [&]( const char* key, const char* val )
        {
            if ( !out.empty() && out.back() != ' ' && out.back() != '\n' )
            {
                out.push_back( sep );
            }
            out += key;
            out.push_back( '=' );
            out += val;
        };
        auto appendU64 = [&]( const std::string_view key, const U64 val )
        {
            if ( !out.empty() && out.back() != ' ' && out.back() != '\n' )
            {
                out.push_back( sep );
            }
            out += key;
            out.push_back( '=' );
            out += std::to_string( val );
        };

        appendU64( "version", 1u );
        if ( !multiLineResultFile )
        {
            appendStr( "run_id", options._runID.c_str() );
        }
        appendStr( "mode", MidFrameAllocModeName( summary._mode ) );
        appendStr( "coverage", Memory::ALLOCATION_COVERAGE_LABEL );
#if defined(ENABLE_MIMALLOC)
        appendU64( "mimalloc", 1u );
#else
        appendU64( "mimalloc", 0u );
#endif
        appendU64( "global_new", summary._hasGlobalNewObserver ? 1u : 0u );
        appendU64( "optick_capture", summary._optickCaptureDetected ? 1u : 0u );
        appendU64( "perf_mode", options._perfMode ? 1u : 0u );
        appendU64( "editor_paused", options._pausedEditor ? 1u : 0u );
        appendStr( "material_view", options._materialView.empty() ? "none" : options._materialView.c_str() );
        appendU64( "serial_view_recording", options._serialViewRecording ? 1u : 0u );
        appendU64( "renderdoc_capture", options._renderDocCapture ? 1u : 0u );
        appendU64( "pipeline_trace", options._pipelineTrace ? 1u : 0u );
        appendU64( "warmup", summary._warmupPresents );
        if ( !multiLineResultFile )
        {
            appendU64( "target", summary._targetPresents );
        }
        appendU64( "measured_frames", summary._measuredFrames );
        appendU64( "measured_presents", summary._measuredPresents );
        appendU64( "fixed_steps_total", summary._fixedStepsTotal );
        appendU64( "minimized_frames", summary._minimizedFrames );
        appendU64( "disallowed_count_total", summary._disallowedCountTotal );
        appendU64( "disallowed_count_max", summary._disallowedCountMax );
        appendU64( "disallowed_bytes_total", summary._disallowedBytesTotal );
        appendU64( "disallowed_bytes_max", summary._disallowedBytesMax );
        appendU64( "disallowed_peak_request_max", summary._disallowedPeakRequestMax );
        appendU64( "allowed_count_total", summary._allowedCountTotal );
        appendU64( "allowed_count_max", summary._allowedCountMax );
        appendU64( "allowed_bytes_total", summary._allowedBytesTotal );
        appendU64( "allowed_bytes_max", summary._allowedBytesMax );
        appendU64( "allowed_peak_request_max", summary._allowedPeakRequestMax );
        appendStr( "allowed_reasons", allowedReasons.c_str() );

        appendU64( "origin_global_new", summary._originTotals[to_base( Memory::AllocationOrigin::GLOBAL_NEW )] );
        appendU64( "origin_eastl_extended", summary._originTotals[to_base( Memory::AllocationOrigin::EASTL_EXTENDED )] );
        appendU64( "origin_eastl_allocator", summary._originTotals[to_base( Memory::AllocationOrigin::EASTL_ALLOCATOR )] );
        appendU64( "origin_dvd_allocator", summary._originTotals[to_base( Memory::AllocationOrigin::DVD_ALLOCATOR )] );
        appendU64( "origin_task_queue", summary._originTotals[to_base( Memory::AllocationOrigin::TASK_QUEUE )] );
        appendU64( "origin_frame_arena_slab", summary._originTotals[to_base( Memory::AllocationOrigin::FRAME_ARENA_SLAB )] );
        appendU64( "origin_command_memory", summary._originTotals[to_base( Memory::AllocationOrigin::COMMAND_MEMORY )] );
        appendU64( "origin_ecs_pool", summary._originTotals[to_base( Memory::AllocationOrigin::ECS_POOL )] );
        appendU64( "origin_script_vm", summary._originTotals[to_base( Memory::AllocationOrigin::SCRIPT_VM )] );

        constexpr std::array phaseNames{ "unattributed", "simulation", "render_recording", "render_submission",
                                         "scene_ui", "editor_ui", "presentation", "view_recording", "visibility",
                                         "node_preparation", "draw_packages", "draw_commands", "command_batching",
                                         "post_processing" };
        static_assert( phaseNames.size() == to_base( Memory::AllocationPhase::COUNT ) );
        for ( size_t i = 0u; i < phaseNames.size(); ++i )
        {
            const std::string key = std::string{ "tag_" } + phaseNames[i];
            appendU64( key + "_count", summary._phaseTotals[i]._count );
            appendU64( key + "_bytes", summary._phaseTotals[i]._bytes );
        }

        appendU64( "ext_imgui_count", summary._externalTotals[to_base( Memory::ExternalAllocationOrigin::IMGUI )]._count );
        appendU64( "ext_imgui_bytes", summary._externalTotals[to_base( Memory::ExternalAllocationOrigin::IMGUI )]._bytes );
        appendU64( "ext_vulkan_count", summary._externalTotals[to_base( Memory::ExternalAllocationOrigin::VULKAN )]._count );
        appendU64( "ext_vulkan_bytes", summary._externalTotals[to_base( Memory::ExternalAllocationOrigin::VULKAN )]._bytes );
        appendU64( "ext_vma_count", summary._externalTotals[to_base( Memory::ExternalAllocationOrigin::VMA )]._count );
        appendU64( "ext_vma_bytes", summary._externalTotals[to_base( Memory::ExternalAllocationOrigin::VMA )]._bytes );
        appendU64( "ext_fontstash_count", summary._externalTotals[to_base( Memory::ExternalAllocationOrigin::FONTSTASH )]._count );
        appendU64( "ext_fontstash_bytes", summary._externalTotals[to_base( Memory::ExternalAllocationOrigin::FONTSTASH )]._bytes );
        appendU64( "ext_jolt_count", summary._externalTotals[to_base( Memory::ExternalAllocationOrigin::JOLT )]._count );
        appendU64( "ext_jolt_bytes", summary._externalTotals[to_base( Memory::ExternalAllocationOrigin::JOLT )]._bytes );
        appendU64( "ext_detour_count", summary._externalTotals[to_base( Memory::ExternalAllocationOrigin::DETOUR )]._count );
        appendU64( "ext_detour_bytes", summary._externalTotals[to_base( Memory::ExternalAllocationOrigin::DETOUR )]._bytes );
        appendU64( "ext_pugixml_count", summary._externalTotals[to_base( Memory::ExternalAllocationOrigin::PUGIXML )]._count );
        appendU64( "ext_pugixml_bytes", summary._externalTotals[to_base( Memory::ExternalAllocationOrigin::PUGIXML )]._bytes );

        appendU64( "unticketed_waits", summary._unticketedWaits );
        appendU64( "late_admissions", summary._lateAdmissions );
        appendU64( "first_offending_epoch", summary._firstOffendingEpoch );
        appendU64( "first_offending_present", summary._firstOffendingPresent );
        appendStr( "failure_reason", summary._failureReason );
        appendStr( "render_outcome", summary._renderOutcome );
        appendStr( "alloc_outcome", summary._allocOutcome );

        if ( multiLineResultFile )
        {
            out.push_back( '\n' );
        }
        return out;
    }

    bool Progress::readyToStop() const noexcept
    {
        if ( _countTicks )
        {
            return !_failed.load( std::memory_order_acquire ) && tickCount() >= _targetPresents;
        }

        return !_failed.load( std::memory_order_acquire ) &&
               _sceneReady.load( std::memory_order_acquire ) &&
               presentCount() >= _targetPresents &&
               _captureComplete.load( std::memory_order_acquire ) &&
               ( !_requireWindowCapture || _windowCaptureComplete.load( std::memory_order_acquire ) );
    }

    bool Configure( const std::span<const std::string_view> arguments, const StartupCompatibility compatibility )
    {
        Runtime& state = State();
        std::string error;
        const ParseResult result = ParseOptions( arguments, state._options, error, compatibility );
        if ( result == ParseResult::DISABLED )
        {
            return true;
        }
        if ( result == ParseResult::ERROR )
        {
            std::fprintf( stderr, "Render smoke test: %s\n", error.c_str() );
            return false;
        }

        if ( !ConfigureNonInteractiveCRT() )
        {
            std::fprintf( stderr, "Render smoke test could not configure noninteractive CRT error reporting.\n" );
            return false;
        }

        const ResourcePath directory{ state._options._outputDirectory };
        if ( !directory.fileSystemPath().is_absolute() || !pathExists( directory ) )
        {
            std::fprintf( stderr, "Render smoke test output must be an existing absolute directory.\n" );
            return false;
        }

        const ResourcePath eventsPath = directory / "events.log";
        FileSystemEntryType eventsType = FileSystemEntryType::NONE;
        if ( getEntryType( eventsPath, eventsType ) != FileError::NONE || eventsType != FileSystemEntryType::NONE )
        {
            std::fprintf( stderr, "Render smoke test output already contains an events log or cannot be inspected.\n" );
            return false;
        }

        if ( !state._options._cameraScript.empty() && !LoadCameraScript( state._options._cameraScript, error ) )
        {
            std::fprintf( stderr, "Render smoke test camera script %s: %s\n", state._options._cameraScript.c_str(), error.c_str() );
            return false;
        }

        if ( state._options._frameCapture._every != 0u &&
             ( entryExists( directory / "frames" ) || createDirectory( directory / "frames" ) != FileError::NONE ) )
        {
            std::fprintf( stderr, "Render smoke test could not create a new frames directory in its output directory.\n" );
            return false;
        }

        state._events = OpenSharedOutput( eventsPath.fileSystemPath() );
        if ( state._events == nullptr )
        {
            std::fprintf( stderr, "Render smoke test could not create its events log.\n" );
            return false;
        }

        if ( state._options._backend == Backend::NONE )
        {
            state._progress.resetForTicks( state._options._targetPresents );
        }
        else
        {
            state._progress.reset( state._options._targetPresents, state._options._windowCapture );
        }
        state._midFrameAllocReducer.reset( state._options._midFrameAllocs,
                                           Config::AllocationTracking::SMOKE_WARMUP_PRESENTS,
                                           state._options._targetPresents );
        {
            using RuntimeOptions::OptionBit;
            const Options& options = state._options;
            const auto bit = []( const bool set, const OptionBit option ) noexcept { return set ? to_base( option ) : 0u; };
            RuntimeOptions::g_options.store( bit( true, OptionBit::ENABLED ) |
                                     bit( options._pausedEditor, OptionBit::PAUSED_EDITOR ) |
                                     bit( options._windowCapture, OptionBit::WINDOW_CAPTURE ) |
                                     bit( options._renderDocCapture, OptionBit::RENDERDOC_CAPTURE ) |
                                     bit( options._pipelineTrace, OptionBit::PIPELINE_TRACE ) |
                                     bit( options._perfMode, OptionBit::PERF_MODE ) |
                                     bit( options._perfMode && options._gpuScopeTimings, OptionBit::GPU_SCOPE_TIMINGS ) |
                                     bit( options._serialViewRecording, OptionBit::SERIAL_VIEW_RECORDING ) |
                                     bit( options._perfMode && options._disableBindingCache, OptionBit::BINDING_CACHE_DISABLED ) |
                                     bit( options._music, OptionBit::MUSIC ) |
                                     bit( options._apiBestPractices, OptionBit::API_BEST_PRACTICES ) |
                                     bit( options._apiSyncValidation, OptionBit::API_SYNC_VALIDATION ) |
                                     bit( options._apiSyncDebugOutput, OptionBit::API_SYNC_DEBUG_OUTPUT ) |
                                     bit( options._midFrameAllocs == MidFrameAllocMode::REPORT, OptionBit::MID_FRAME_ALLOCS_REPORT ) |
                                     bit( options._midFrameAllocs == MidFrameAllocMode::GATE, OptionBit::MID_FRAME_ALLOCS_GATE ) |
                                     bit( !options._cameraScript.empty(), OptionBit::CAMERA_SCRIPT ) |
                                     bit( options._freezeSimulation, OptionBit::FREEZE_SIMULATION ) |
                                     bit( options._fixedCaptureStep, OptionBit::FIXED_CAPTURE_STEP ) |
                                     bit( options._frameCapture._every != 0u, OptionBit::FRAME_CAPTURE ),
                                     std::memory_order_relaxed );
            RuntimeOptions::g_msaaSamples.store( options._msaaSamples, std::memory_order_relaxed );
            RuntimeOptions::g_parallaxQuality.store( options._parallaxQuality, std::memory_order_relaxed );
            RuntimeOptions::g_logicalCores.store( options._logicalCores, std::memory_order_relaxed );
        }
        char msaaText[8]{ "config" };
        if ( state._options._msaaSamples != MSAA_SAMPLES_FROM_CONFIG )
        {
            std::snprintf( msaaText, sizeof( msaaText ), "%u", to_U32( state._options._msaaSamples ) );
        }
        char parallaxText[8]{ "config" };
        if ( state._options._parallaxQuality != PARALLAX_QUALITY_FROM_CONFIG )
        {
            std::snprintf( parallaxText, sizeof( parallaxText ), "%u", to_U32( state._options._parallaxQuality ) );
        }
        Emit( "START run=%s target=%u backend=%s project=%s scene=%s music=%u msaa=%s parallax=%s bestPractices=%u syncValidation=%u syncDebugOutput=%u depth=%s",
              state._options._runID.c_str(), state._options._targetPresents,
              BackendName( state._options._backend ),
              state._options._project.empty() ? "<default>" : state._options._project.c_str(),
              state._options._scene.empty() ? "<first>" : state._options._scene.c_str(),
              state._options._music ? 1u : 0u,
              msaaText,
              parallaxText,
              state._options._apiBestPractices ? 1u : 0u,
              state._options._apiSyncValidation ? 1u : 0u,
              state._options._apiSyncDebugOutput ? 1u : 0u,
              Config::Depth::REVERSE_Z ? "reversed" : "forward" );
        if ( state._options._fixedCaptureStep )
        {
            Emit( "FIXED_CAPTURE_STEP step_us=%" PRIu64, FIXED_UPDATE_RATE_US );
        }
        if ( state._options._supervisorGate )
        {
#if defined(IS_WINDOWS_BUILD)
            Emit( "SUPERVISOR_WAIT pid=%u", to_U32( GetCurrentProcessId() ) );
            const SupervisorGateResult gateResult = WaitForSupervisorGate( state._options._outputDirectory, 20'000u );
            if ( gateResult != SupervisorGateResult::RELEASED )
            {
                Fail( "supervisor", gateResult == SupervisorGateResult::TIMED_OUT
                                    ? "Timed out waiting for process ownership verification"
                                    : "Invalid process ownership gate",
                      IO_FAILURE_EXIT );
            }
            Emit( "SUPERVISOR_RELEASED" );
#else
            Fail( "supervisor", "The process ownership gate is available only on Windows", IO_FAILURE_EXIT );
#endif
        }
        return true;
    }

    Backend SelectedBackend() noexcept
    {
        return State()._options._backend;
    }

    const std::string& OutputDirectory() noexcept
    {
        return State()._options._outputDirectory;
    }

    const std::string& ExpectedGPU() noexcept
    {
        return State()._options._expectedGPU;
    }

    const std::string& Project() noexcept
    {
        return State()._options._project;
    }

    const std::string& Scene() noexcept
    {
        return State()._options._scene;
    }

    MaterialDebugFlag MaterialView() noexcept
    {
        return TypeUtil::StringToMaterialDebugFlag( State()._options._materialView );
    }

    void ReportGPU( const char* uuid, const char* name ) noexcept
    {
        if ( Enabled() )
        {
            Emit( "GPU uuid=%s name=%s", uuid, name );
        }
    }

    void ReportOpenGLSPIRVSupport( const char* level ) noexcept
    {
        if ( Enabled() )
        {
            Emit( "GL_SPIRV_SUPPORT level=%s", level );
        }
    }

    void ReportGPUCandidate( const size_t index, const bool selected, const bool supported, const char* type, const U64 deviceLocalMiB,
                             const char* apiVersion, const char* reason, const char* uuid, const char* name ) noexcept
    {
        if ( Enabled() )
        {
            Emit( "GPU_CANDIDATE index=%zu selected=%u supported=%u type=%s device_local_mib=%" PRIu64 " api=%s reason=%s uuid=%s name=%s",
                  index, selected ? 1u : 0u, supported ? 1u : 0u, type, deviceLocalMiB, apiVersion, reason, uuid, name );
        }
    }

    void ReportGPUPreference( const char* outcome, const char* uuid, const char* name ) noexcept
    {
        if ( Enabled() )
        {
            Emit( "GPU_PREFERENCE outcome=%s uuid=%s name=%s", outcome, uuid, name );
        }
    }

    void ReportVulkanLoaderWarning( const std::string_view message ) noexcept
    {
        if ( !Enabled() )
        {
            return;
        }

        std::array<char, 2048> line{};
        const size_t length = std::min( message.size(), line.size() - 1u );
        for ( size_t i = 0u; i < length; ++i )
        {
            const char c = message[i];
            line[i] = c == '\r' || c == '\n' || c == '\t' ? ' ' : c;
        }
        Emit( "VULKAN_LOADER_WARNING truncated=%u message=%s", length < message.size() ? 1u : 0u, line.data() );
    }

    void ReportDeviceFaultSupport( const bool enabled, const bool vendorBinary ) noexcept
    {
        if ( Enabled() )
        {
            Emit( "DEVICE_FAULT enabled=%u vendor_binary=%u", enabled ? 1u : 0u, vendorBinary ? 1u : 0u );
        }
    }

    void ReportVulkanToolEnumerationSkipped() noexcept
    {
        if ( RenderDocCaptureRequested() )
        {
            Emit( "VULKAN_TOOL_ENUMERATION status=skipped reason=renderdoc_capture" );
        }
    }

    void ReportPipelineTrace( const char* program, const I64 guid, const bool graphics, const bool wireframe,
                              const std::span<const PipelineTraceStage> stages ) noexcept
    {
        if ( PipelineTraceRequested() )
        {
            Runtime& state = State();
            std::lock_guard<std::mutex> lock( state._eventMutex );
            if ( !WritePipelineTrace( state._events, program, guid, graphics, wireframe, stages ) )
            {
                FailOutput();
            }
        }
    }

    bool WriteDeviceFaultBinary( const std::span<const U8> bytes ) noexcept
    {
        if ( !Enabled() || bytes.empty() )
        {
            return false;
        }

        const std::filesystem::path path = std::filesystem::path{ State()._options._outputDirectory } / "device-fault.bin";
        std::FILE* output = OpenSharedOutput( path );
        if ( output == nullptr )
        {
            return false;
        }
        const bool written = std::fwrite( bytes.data(), 1u, bytes.size(), output ) == bytes.size();
        const bool closed = std::fclose( output ) == 0;
        return written && closed;
    }

    void RecordSceneLoadPresent( const U64 gapUS ) noexcept
    {
        if ( !Enabled() )
        {
            return;
        }

        LoadPresentStats& stats = LoadPresents();
        ++stats._count;
        stats._totalGapUS += gapUS;
        stats._maxGapUS = std::max( stats._maxGapUS, gapUS );
        if ( gapUS > to_U64( Config::Startup::LOADING_PRESENT_BUDGET_MS ) * 1000u )
        {
            ++stats._overBudget;
        }
    }

    void ReportSceneLoad( const U64 loadUS, const bool success ) noexcept
    {
        if ( !Enabled() )
        {
            return;
        }

        const LoadPresentStats& stats = LoadPresents();
        const U64 averageGapUS = stats._count == 0u ? 0u : stats._totalGapUS / stats._count;
        Emit( "SCENE_LOAD_PRESENTS success=%u count=%" PRIu64 " loadMs=%" PRIu64 " avgGapMs=%" PRIu64 " maxGapMs=%" PRIu64 " budgetMs=%u overBudget=%" PRIu64,
              success ? 1u : 0u, stats._count, loadUS / 1000u, averageGapUS / 1000u, stats._maxGapUS / 1000u,
              Config::Startup::LOADING_PRESENT_BUDGET_MS, stats._overBudget );
        if ( stats._frameEnds > 0u )
        {
            Emit( "SCENE_LOAD_DEFERRED_DELETES peak=%" PRIu64 " peakWaitingOnUploads=%" PRIu64 " uploadBusyFrameEnds=%" PRIu64 " frameEnds=%" PRIu64,
                  stats._peakDeferredDeletions, stats._peakDeletionsWaitingOnUploads, stats._uploadBusyFrameEnds, stats._frameEnds );
        }
    }

    void RecordDeferredDeletionBacklog( const U64 pending, const U64 waitingOnUploads, const bool uploadsPending ) noexcept
    {
        if ( !Enabled() )
        {
            return;
        }

        LoadPresentStats& stats = LoadPresents();
        stats._peakDeferredDeletions = std::max( stats._peakDeferredDeletions, pending );
        stats._peakDeletionsWaitingOnUploads = std::max( stats._peakDeletionsWaitingOnUploads, waitingOnUploads );
        ++stats._frameEnds;
        if ( uploadsPending )
        {
            ++stats._uploadBusyFrameEnds;
        }
    }

    void MarkSceneReady() noexcept
    {
        if ( Enabled() )
        {
            State()._progress.markSceneReady();
            Emit( "SCENE_READY" );
        }
    }

    void BeginSceneCheck() noexcept
    {
        if ( Enabled() )
        {
            State()._pendingSceneChecks.fetch_add( 1u, std::memory_order_relaxed );
        }
    }

    void EndSceneCheck() noexcept
    {
        if ( Enabled() )
        {
            State()._pendingSceneChecks.fetch_sub( 1u, std::memory_order_relaxed );
        }
    }

    void BeginFrame() noexcept
    {
        if ( Enabled() )
        {
            Runtime& state = State();
            state._skipCaptureFrame = false;
            state._progress.beginFrame();
        }
    }

    void SkipCaptureFrame() noexcept
    {
        State()._skipCaptureFrame = true;
    }

    U64 CapturePostFXStepUS( const U64 gameTimeUS ) noexcept
    {
        // A missed acquisition drops the GPU commands, so the next draw still owes that exposure step.
        const Runtime& state = State();
        return state._skipCaptureFrame ? 0u : gameTimeUS - state._sceneRuntimeUS;
    }

    void MarkSceneFrame( const U64 sceneRuntimeUS ) noexcept
    {
        if ( Enabled() )
        {
            Runtime& state = State();
            if ( state._options._fixedCaptureStep && state._progress.sceneReady() )
            {
                if ( state._skipCaptureFrame )
                {
                    return;
                }
                if ( sceneRuntimeUS != CameraScriptTimeUS( state._progress.presentCount(), FIXED_UPDATE_RATE_US ) )
                {
                    Fail( "capture_timing", "Scene time diverged from the fixed capture clock", CAPTURE_FAILURE_EXIT );
                }
                state._sceneRuntimeUS = sceneRuntimeUS;
            }
            state._progress.markSceneFrame();
        }
    }

    void ConfigureMaterialView() noexcept
    {
        const auto report = []( const Material::DebugViewStatus status ) noexcept
        {
            Runtime& state = State();
            if ( status == Material::DebugViewStatus::PENDING )
            {
                state._progress.markViewPending();
            }
            else if ( state._materialViewFailure.tryClaim() )
            {
                state._progress.fail();
                Emit( "MATERIAL_VIEW_FAILED" );
            }
        };
        Material::OnStartup( MaterialView(), report );
    }

    void SavePresentedCapture( const ImageReadbackData& scene, const ImageReadbackData& editor )
    {
        const ResourcePath directory{ OutputDirectory() };
        if ( !SaveReadback( directory / "scene.png", scene ) )
        {
            FinishCapture( false );
            Fail( "capture", "Unable to save scene image", CAPTURE_FAILURE_EXIT );
        }
        const bool shouldSaveWindow = WindowCaptureRequested();
        if ( shouldSaveWindow && !SaveReadback( directory / "editor.pending.png", editor ) )
        {
            Fail( "window_capture", "Unable to save editor image", CAPTURE_FAILURE_EXIT );
        }
        FinishCapture( true );
        if ( shouldSaveWindow )
        {
            FinishWindowCapture( true );
        }
    }

    bool RecordPresent( const bool mainWindow, const bool successful, const bool recreating ) noexcept
    {
        AllocationTrackerSmokeAccess::ScopedUntracked untracked{};
        Runtime& state = State();
        if ( !Enabled() || !state._progress.recordPresent( mainWindow, successful, recreating ) )
        {
            return false;
        }

        const U32 presentCount = state._progress.presentCount();
        if ( MidFrameAllocsActive() && presentCount == Config::AllocationTracking::SMOKE_WARMUP_PRESENTS )
        {
            std::lock_guard<std::mutex> lock( state._eventMutex );
            state._midFrameAllocReducer.markWindowStart( Profiler::IsCaptureActive(), Profiler::CaptureGeneration() );
        }

        Emit( "PRESENT count=%u", presentCount );
        return true;
    }

    void RecordTick( const bool simulationFrozen ) noexcept
    {
        Runtime& state = State();
        if ( Enabled() && state._progress.recordTick( simulationFrozen ) )
        {
            Emit( "TICK count=%u", state._progress.tickCount() );
        }
    }

    bool InMidFrameAllocMeasurementWindow( const U32 presentsBefore ) noexcept
    {
        if ( !MidFrameAllocsActive() )
        {
            return false;
        }

        const Runtime& state = State();
        return state._progress.sceneReady() &&
               presentsBefore >= Config::AllocationTracking::SMOKE_WARMUP_PRESENTS &&
               presentsBefore < state._options._targetPresents;
    }

    void RecordAllocationSample( const Memory::FrameAllocationSnapshot& snapshot,
                                 const U32 presentsBefore,
                                 const U32 presentsAfter ) noexcept
    {
        if ( !MidFrameAllocsActive() )
        {
            return;
        }

        AllocationTrackerSmokeAccess::ScopedUntracked untracked{};
        Runtime& state = State();
        std::lock_guard<std::mutex> lock( state._eventMutex );
        state._midFrameAllocReducer.recordSample( snapshot,
                                                  presentsBefore,
                                                  presentsAfter,
                                                  Profiler::IsCaptureActive(),
                                                  Profiler::CaptureGeneration() );
    }

    void RecordUnarmedLoop( const U32 presentsBefore,
                            const U32 presentsAfter,
                            const bool frameStartedOk,
                            const bool wasMinimized ) noexcept
    {
        if ( !MidFrameAllocsActive() )
        {
            return;
        }

        AllocationTrackerSmokeAccess::ScopedUntracked untracked{};
        Runtime& state = State();
        std::lock_guard<std::mutex> lock( state._eventMutex );
        state._midFrameAllocReducer.recordUnarmedLoop( presentsBefore,
                                                       presentsAfter,
                                                       frameStartedOk,
                                                       wasMinimized,
                                                       Profiler::IsCaptureActive(),
                                                       Profiler::CaptureGeneration() );
    }

    bool TryBeginCapture() noexcept
    {
        Runtime& state = State();
        if ( Enabled() && state._progress.tryBeginCapture( state._options._fixedCaptureStep ) )
        {
            Warmup::GetCounters().closeFrameGapWindow( to_U64( Time::App::ElapsedMicroseconds() ) );
            Emit( "CAPTURE_START" );
            return true;
        }
        return false;
    }

    void FinishCapture( const bool successful ) noexcept
    {
        if ( Enabled() )
        {
            State()._progress.finishCapture( successful );
            Emit( "CAPTURE_%s", successful ? "COMPLETE" : "FAILED" );
        }
    }

    void FinishWindowCapture( const bool successful ) noexcept
    {
        if ( WindowCaptureRequested() )
        {
            State()._progress.finishWindowCapture( successful );
            Emit( "WINDOW_CAPTURE_%s presents=%u", successful ? "COMPLETE" : "FAILED", State()._progress.presentCount() );
        }
    }

    bool ReadyToStop() noexcept
    {
        // A pending scene check extends the run rather than failing a short one; checks are bounded
        Runtime& state = State();
        return Enabled() && state._progress.readyToStop() && state._pendingSceneChecks.load( std::memory_order_relaxed ) == 0u;
    }

    U32 PresentCount() noexcept
    {
        return State()._progress.presentCount();
    }

    bool SceneReady() noexcept
    {
        return Enabled() && State()._progress.sceneReady();
    }

    const std::string& CameraScriptSource() noexcept
    {
        return State()._options._cameraScript;
    }

    U64 CameraStepUS() noexcept
    {
        return State()._options._cameraStepUS;
    }

    void ReportSimulationReset( const Divide::Scene& scene )
    {
        if ( Enabled() )
        {
            constexpr std::string_view FORMAT =
                "[SimulationReset] captured={} rebased={} restored={} memoryBytes={} captureMs={} resetMs={}";
            const auto& stats = scene.simulationBaseline().stats();
            Console::printfn( FORMAT,                    //format
                              stats._capturedTransforms, //args
                              stats._rebasedTransforms,  //args
                              stats._restoredTransforms, //args
                              stats._memoryBytes,        //args
                              stats._captureMS,          //args
                              stats._resetMS );          //args
        }
    }

    void OnSceneFrameStart( Divide::Scene& scene )
    {
        Runtime& state = State();
        if ( state._progress.consumeSimulationReset( state._options._resetSimulationAtPresent ) )
        {
            scene.requestSimulationReset();
        }
    }

    void ReportCameraScriptStart( const size_t keyCount, const U64 durationUS ) noexcept
    {
        if ( !CameraScriptRequested() )
        {
            return;
        }

        Runtime& state = State();
        state._cameraTrackDurationUS = durationUS;
        state._cameraScriptStarted = true;
        const std::string& source = state._options._cameraScript;
        const size_t nameStart = source.find_last_of( "/\\" );
        const char* name = source.c_str() + ( nameStart == std::string::npos ? 0u : nameStart + 1u );
        Emit( "CAMERA_SCRIPT_START source=%s keys=%zu duration_us=%" PRIu64 " step_us=%" PRIu64 " freeze=%u",
              name, keyCount, durationUS, state._options._cameraStepUS, state._options._freezeSimulation ? 1u : 0u );
    }

    void ReportCameraScriptEnd( const U32 present ) noexcept
    {
        if ( CameraScriptRequested() )
        {
            Emit( "CAMERA_SCRIPT_END present=%u", present );
        }
    }

    bool FrameCaptureDue( const U32 present ) noexcept
    {
        const Runtime& state = State();
        return FrameCaptureRequested() && !state._frameCaptureTruncated && ShouldCaptureFrame( present, state._options._frameCapture );
    }

    void FrameCaptureRelativePath( const U32 present, const std::span<char> buffer ) noexcept
    {
        if ( !buffer.empty() )
        {
            std::snprintf( buffer.data(), buffer.size(), "frames/frame-%06u.png", present );
        }
    }

    void RecordMissingHeightImport() noexcept
    {
        if ( Enabled() )
        {
            State()._missingHeightImports.fetch_add( 1u, std::memory_order_relaxed );
        }
    }

    void RecordBC4LoadFailure() noexcept
    {
        if ( Enabled() )
        {
            State()._bc4LoadFailures.fetch_add( 1u, std::memory_order_relaxed );
        }
    }

    ParallaxMetrics MeasureParallax( const ImageReadbackData& data, const bool sources ) noexcept
    {
        ParallaxMetrics result{};
        if ( data._numComponents != 4u || data._data.size() != to_size( data._width ) * data._height * 4u )
        {
            return result;
        }

        std::bitset<Config::MAX_CONCURRENT_MATERIALS> materials;
        std::bitset<Config::Decals::MAX_ACTIVE_DECALS> decalsSeen;
        std::bitset<256> layers;
        // Only opaque debug outputs carry the alpha tag. RGB holds either source indices
        // or total iterations, longest march and receiver/decal counts plus a check nibble.
        for ( size_t i = 0u; i < data._data.size(); i += 4u )
        {
            if ( data._data[i + 3u] != Byte{ 173 } )
            {
                continue;
            }
            const U32 red = std::to_integer<U32>( data._data[i + ( data._sourceIsBGR ? 2u : 0u )] );
            const U32 green = std::to_integer<U32>( data._data[i + 1u] );
            const U32 blue = std::to_integer<U32>( data._data[i + ( data._sourceIsBGR ? 0u : 2u )] );
            if ( sources )
            {
                const U32 kind = blue & 7u;
                if ( ( blue >> 3u ) != ( ( red + 3u * green + 7u * kind + 11u ) & 31u ) )
                {
                    continue;
                }
                const size_t index = red + ( green << 8u );
                if ( kind == 1u && index < materials.size() )
                {
                    materials.set( index );
                }
                else if ( kind == 2u || kind == 3u )
                {
                    layers.set( red );
                    if ( kind == 3u )
                    {
                        layers.set( green );
                    }
                }
                else if ( kind == 4u && index < decalsSeen.size() )
                {
                    decalsSeen.set( index );
                }
                continue;
            }
            const U32 steps = red;
            const U32 longest = green & 63u;
            const U32 counts = blue & 63u;
            const U32 surface = counts & 3u;
            const U32 decals = counts >> 2u;
            const U32 rays = decals + ( surface == 0u ? 0u : 1u );
            const U32 check = ( green >> 6u ) | ( ( blue >> 6u ) << 2u );
            if ( rays == 0u || check != ( ( steps + 3u * longest + 7u * counts + 11u ) & 15u ) )
            {
                continue;
            }
            if ( longest == 63u && steps == 255u )
            {
                ++result._overflowPixels;
                continue;
            }
            if ( longest > 32u || steps < longest || steps > longest * rays )
            {
                continue;
            }
            result._meshPixels += surface == 1u ? 1u : 0u;
            result._terrainPixels += surface >= 2u ? 1u : 0u;
            result._terrainLayerPixels += surface >= 2u ? surface - 1u : 0u;
            result._decalRays += decals;
            result._steps += steps;
            result._maxSteps = std::max( result._maxSteps, longest );
        }
        result._materials = materials.count();
        result._decals = decalsSeen.count();
        result._layers = layers.count();
        return result;
    }

    void RecordScenePixels( const U32 present, const ImageReadbackData& data ) noexcept
    {
        const MaterialDebugFlag view = MaterialView();
        if ( !DebugViewEncodesData( view ) )
        {
            return;
        }
        if ( view == MaterialDebugFlag::PARALLAX_SOURCES )
        {
            const ParallaxMetrics m = MeasureParallax( data, true );
            Emit( "[ParallaxMetrics] present=%u materials=%zu terrain_layers=%zu decals=%zu",
                  present, m._materials, m._layers, m._decals );
        }
        else if ( view == MaterialDebugFlag::PARALLAX_METRICS )
        {
            const ParallaxMetrics m = MeasureParallax( data, false );
            const U64 rays = m._meshPixels + m._terrainPixels + m._decalRays;
            Emit( "[ParallaxMetrics] present=%u mesh_pixels=%" PRIu64 " terrain_pixels=%" PRIu64 " terrain_layer_pixels=%" PRIu64
                  " decal_rays=%" PRIu64 " rays=%" PRIu64 " avg_steps=%.3f max_steps=%u overflow_pixels=%u failed_height_import_slots=%u bc4_load_failures=%u",
                  present, m._meshPixels, m._terrainPixels, m._terrainLayerPixels, m._decalRays, rays,
                  rays == 0u ? 0.0 : to_D64( m._steps ) / to_D64( rays ), m._maxSteps, m._overflowPixels,
                  State()._missingHeightImports.load( std::memory_order_relaxed ),
                  State()._bc4LoadFailures.load( std::memory_order_relaxed ) );
        }
    }

    void RecordFrameCapture( const U32 present, const U64 bytes ) noexcept
    {
        if ( !FrameCaptureRequested() )
        {
            return;
        }

        Runtime& state = State();
        if ( state._frameCaptures == 0u )
        {
            state._frameFirst = present;
        }
        state._frameLast = present;
        ++state._frameCaptures;
        if ( !CheckedAddU64( state._frameCaptureBytes, bytes ) || state._frameCaptureBytes >= Config::SmokeCapture::MAX_BYTES )
        {
            state._frameCaptureTruncated = true;
        }

        std::array<char, 64> file{};
        FrameCaptureRelativePath( present, file );
        if ( state._options._fixedCaptureStep )
        {
            Emit( "CAPTURE_TIMING present=%u scene_us=%" PRIu64, present, state._sceneRuntimeUS );
        }
        if ( state._cameraScriptStarted )
        {
            const U64 trackUS = std::min( CameraScriptTimeUS( present - 1u, state._options._cameraStepUS ), state._cameraTrackDurationUS );
            Emit( "FRAME_CAPTURE present=%u file=%s bytes=%" PRIu64 " track_us=%" PRIu64, present, file.data(), bytes, trackUS );
        }
        else
        {
            Emit( "FRAME_CAPTURE present=%u file=%s bytes=%" PRIu64 " track_us=none", present, file.data(), bytes );
        }
        if ( state._frameCaptureTruncated )
        {
            Emit( "FRAME_CAPTURE_LIMIT present=%u bytes=%" PRIu64, present, state._frameCaptureBytes );
        }
    }

    void SaveFrameCapture( const U32 present, const ImageReadbackData& image )
    {
        std::array<char, 64> relativePath{};
        FrameCaptureRelativePath( present, relativePath );
        const ResourcePath path = ResourcePath{ OutputDirectory() } / relativePath.data();
        if ( !SaveReadback( path, image ) )
        {
            Fail( "frame_capture", "Unable to save frame image", CAPTURE_FAILURE_EXIT );
        }

        U64 bytes = 0u;
        if ( fileSize( path, bytes ) != FileError::NONE )
        {
            Fail( "frame_capture", "Unable to inspect the saved frame image", CAPTURE_FAILURE_EXIT );
        }
        RecordScenePixels( present, image );
        RecordFrameCapture( present, bytes );
    }

    void RecordAppStop( const bool normalStop ) noexcept
    {
        if ( Enabled() )
        {
            State()._normalStop = normalStop;
            Emit( "APP_STOP normal=%u", normalStop ? 1u : 0u );
        }
    }

    std::string FormatResultRecord( const Options& options, const std::string_view status, const U32 progress )
    {
        const bool pictures = options._backend != Backend::NONE;
        return fmt::format( "run_id={}\nstatus={}\nbackend={}\n{}={}\ntarget={}\ncapture={}\nwindow_capture={}\n",
                            options._runID,
                            status,
                            BackendName( options._backend ),
                            ProgressUnit( options._backend ),
                            progress,
                            options._targetPresents,
                            pictures ? "scene.png" : "not_applicable",
                            !pictures ? "not_applicable" : options._windowCapture ? "editor.png" : "not_requested" );
    }

    void RecordUserQuit() noexcept
    {
        if ( Enabled() )
        {
            State()._userQuit = true;
            Emit( "USER_QUIT %s=%u", ProgressUnit( State()._options._backend ), ProgressCount( State() ) );
        }
    }

    bool Complete( const bool engineClean ) noexcept
    {
        AllocationTrackerSmokeAccess::ScopedUntracked untracked{};
        Runtime& state = State();
        if ( !Enabled() )
        {
            return engineClean;
        }

        const RunOutcome outcome = ClassifyResult( engineClean, state._normalStop, state._progress.readyToStop(), state._userQuit );
        const bool renderSuccess = outcome == RunOutcome::SUCCESS;
        if ( renderSuccess && state._pendingSceneChecks.load( std::memory_order_relaxed ) > 0u )
        {
            Fail( "scene_check", "a scene self-check (see the scene's log) was still pending when the run stopped", SCENE_CHECK_FAILURE_EXIT );
        }
        bool success = renderSuccess;
        std::string extraResultFields;

        if ( MidFrameAllocsActive() )
        {
            MidFrameAllocSummary summary{};
            {
                std::lock_guard<std::mutex> lock( state._eventMutex );
                summary = state._midFrameAllocReducer.finalize( renderSuccess,
                                                                Profiler::IsCaptureActive(),
                                                                Profiler::CaptureGeneration() );
            }
            const std::string eventRecord = FormatMidFrameAllocRecord( state._options, summary, false );
            Emit( "%s", eventRecord.c_str() );

            const bool allocSuccess = summary._coverageOk &&
                                      ( state._options._midFrameAllocs == MidFrameAllocMode::REPORT || summary._budgetOk );
            success = renderSuccess && allocSuccess;
            extraResultFields = FormatMidFrameAllocRecord( state._options, summary, true );
        }

        const HeatHaze::Counters& heatHaze = HeatHaze::GetCounters();
        Emit( "HEAT_HAZE drawn=%" PRIu64 " skipped=%" PRIu64 " peak_volumes=%u",
              heatHaze.drawnFrames.load( std::memory_order_relaxed ),
              heatHaze.skippedFrames.load( std::memory_order_relaxed ),
              heatHaze.peakVolumes.load( std::memory_order_relaxed ) );

        const VolumetricScattering::Counters& volumetric = VolumetricScattering::GetCounters();
        Emit( "VOLUMETRIC_SCATTERING marched=%" PRIu64 " skipped=%" PRIu64 " history_resets=%" PRIu64 " march=%ux%u lights=%u",
              volumetric.marchedFrames.load( std::memory_order_relaxed ),
              volumetric.skippedFrames.load( std::memory_order_relaxed ),
              volumetric.historyResets.load( std::memory_order_relaxed ),
              volumetric.marchWidth.load( std::memory_order_relaxed ),
              volumetric.marchHeight.load( std::memory_order_relaxed ),
              volumetric.lightCount.load( std::memory_order_relaxed ) );

        std::array<char, 768> warmupLine{};
        const std::string_view warmup = Warmup::FormatReport( Warmup::GetCounters().report(), warmupLine );
        Emit( "%.*s", to_I32( warmup.size() ), warmup.data() );

        const char* const status = success ? "success" : outcome == RunOutcome::USER_CLOSED ? "user_closed" : "failed";
        Emit( "RESULT status=%s %s=%u", status, ProgressUnit( state._options._backend ), ProgressCount( state ) );

        const std::filesystem::path resultPath = std::filesystem::path{ state._options._outputDirectory } / "result.txt";
        std::FILE* output = OpenSharedOutput( resultPath );
        if ( output == nullptr )
        {
            std::fprintf( stderr, "Render smoke test could not create its result record.\n" );
            return false;
        }

        const std::string base = FormatResultRecord( state._options, status, ProgressCount( state ) );
        const bool baseWritten = std::fwrite( base.data(), 1u, base.size(), output ) == base.size();
        if ( CameraScriptRequested() || FreezeSimulationRequested() || FrameCaptureRequested() )
        {
            std::array<char, 2048> line{};
            const int length = std::snprintf( line.data(), line.size(),
                                              "camera_script=%s\ncamera_step_us=%" PRIu64 "\nfreeze_simulation=%u\nfixed_capture_step=%u\nframe_captures=%u\n"
                                              "frame_capture_bytes=%" PRIu64 "\nframe_capture_truncated=%u\nframe_first=%u\nframe_last=%u\n",
                                              state._options._cameraScript.empty() ? "none" : state._options._cameraScript.c_str(),
                                              state._options._cameraStepUS,
                                              state._options._freezeSimulation ? 1u : 0u,
                                              state._options._fixedCaptureStep ? 1u : 0u,
                                              state._frameCaptures,
                                              state._frameCaptureBytes,
                                              state._frameCaptureTruncated ? 1u : 0u,
                                              state._frameFirst,
                                              state._frameLast );
            if ( length > 0 && to_size( length ) < line.size() )
            {
                extraResultFields.append( line.data(), to_size( length ) );
            }
        }
        const bool extraWritten = extraResultFields.empty() ||
                                  std::fwrite( extraResultFields.data(), 1u, extraResultFields.size(), output ) == extraResultFields.size();
        const bool written = baseWritten && extraWritten;
        const bool closed = std::fclose( output ) == 0;
        const bool eventsClosed = std::fclose( state._events ) == 0;
        state._events = nullptr;
        if ( !written || !closed || !eventsClosed )
        {
            std::fprintf( stderr, "Render smoke test could not finish its result record.\n" );
            return false;
        }
        return success || outcome == RunOutcome::USER_CLOSED;
    }

    std::FILE* BeginFailure( const char* kind ) noexcept
    {
        Runtime& state = State();
        if ( !state._failureLatch.tryClaim() )
        {
            for ( ;; )
            {
                std::this_thread::sleep_for( std::chrono::milliseconds( 50 ) );
            }
        }

        state._progress.fail();
        const std::filesystem::path failurePath = std::filesystem::path{ state._options._outputDirectory } / "failure.txt";
        std::FILE* output = OpenSharedOutput( failurePath );
        if ( output == nullptr ||
             std::fprintf( output, "kind=%s\nrun_id=%s\n%s=%u\n", kind, state._options._runID.c_str(),
                           ProgressUnit( state._options._backend ), ProgressCount( state ) ) < 0 ||
             std::fflush( output ) != 0 )
        {
            FailOutput();
        }
        return output;
    }

    void EndFailure( std::FILE* output, const int exitCode ) noexcept
    {
        if ( std::ferror( output ) != 0 || std::fflush( output ) != 0 || std::fclose( output ) != 0 )
        {
            FailOutput();
        }

#if defined(IS_WINDOWS_BUILD)
        if ( State()._options._debugger )
        {
            DebugBreak( true );
        }
#endif
        std::_Exit( exitCode );
    }

    void Fail( const char* kind, const char* detail, const int exitCode ) noexcept
    {
        std::FILE* output = BeginFailure( kind );
        if ( std::fprintf( output, "detail=%s\n", detail != nullptr ? detail : "" ) < 0 )
        {
            FailOutput();
        }
        EndFailure( output, exitCode );
    }
}
