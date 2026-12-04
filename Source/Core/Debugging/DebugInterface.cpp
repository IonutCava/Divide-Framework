

#include "Headers/DebugInterface.h"

#include "Core/Headers/Configuration.h"
#include "Core/Headers/Kernel.h"
#include "Core/Headers/Application.h"
#include "Core/Headers/PlatformContext.h"
#include "Core/Time/Headers/ApplicationTimer.h"
#include "Core/Time/Headers/ProfileTimer.h"

#include "Platform/Video/Headers/GFXDevice.h"

#if ENABLE_FUNCTION_PROFILING
#include "Rendering/Camera/Headers/CameraAnimator.h"
#endif

namespace Divide
{
    void DebugInterface::idle( const PlatformContext& context )
    {
#       if ENABLE_FUNCTION_PROFILING || DVD_ALLOCATION_TRACKING
            PROFILE_SCOPE_AUTO( Profiler::Category::GUI );

            if ( !enabled() )
            {
                return;
            }

            if ( GFXDevice::FrameCount() % (Config::TARGET_FRAME_RATE / (Config::Build::IS_DEBUG_BUILD ? 4 : 2)) == 0 )
            {
#               if ENABLE_FUNCTION_PROFILING
                const LoopTimingData& timingData = Attorney::KernelDebugInterface::timingData( context.kernel() );

                Util::StringFormatTo( _output, "Scene Update Loops: {}", timingData.updateLoops() );

                const PerformanceMetrics perfMetrics = context.gfx().getPerformanceMetrics();

                _output.append( "\n" );
                _output.append( context.app().timer().benchmarkReport());
                _output.append( "\n" );
                _output.append( Util::StringFormat( "GPU: [ {:5.5f} ms] [DrawCalls: {}] [Vertices: {}] [Primitives: {}]",
                                                    perfMetrics._gpuTimeInMS,
                                                    context.gfx().frameDrawCallsPrev(),
                                                    perfMetrics._verticesSubmitted,
                                                    perfMetrics._primitivesGenerated ) );

                const CameraAnimatorStats cameraStats = CameraAnimator::Stats();
                _output.append( "\n" );
                _output.append( Util::StringFormat( "CameraAnimator: [playbacks: {}] [lookAt ok/miss: {}/{}] [{:.3f} ms]",
                                                    cameraStats._activePlaybacks,
                                                    cameraStats._lookAtNodesResolved,
                                                    cameraStats._lookAtNodesMissing,
                                                    Time::MicrosecondsToMilliseconds<F32>( cameraStats._lastUpdateUS ) ) );

                _output.append( "\n" );
                _output.append( Time::ProfileTimer::printAll() );
#               else
                _output.clear();
#               endif //ENABLE_FUNCTION_PROFILING

#               if DVD_ALLOCATION_TRACKING
                if ( Memory::RuntimeAllocationTrackingEnabled() )
                {
                    const Memory::FrameAllocationSnapshot& allocSnap = Attorney::KernelDebugInterface::lastAllocationSnapshot( context.kernel() );
                    Str<256> allocLine;
                    if ( allocSnap._epoch == 0u && allocSnap._failureFlags == Memory::COVERAGE_OK )
                    {
                        allocLine = "MidFrameAllocs: [unarmed]";
                    }
                    else if ( !allocSnap._valid )
                    {
                        Util::StringFormatTo( allocLine,
                                              "MidFrameAllocs: [INVALID epoch={} flags=0x{:x}]",
                                              allocSnap._epoch,
                                              allocSnap._failureFlags );
                    }
                    else
                    {
                        const Memory::AllocationBucket allowed = allocSnap.totalAllowed();
                        Util::StringFormatTo( allocLine,
                                              "MidFrameAllocs: [disallowed: {} ({} B, peak {} B)] [allowed: {} ({} B)] [unticketed_waits: {}]",
                                              allocSnap._disallowed._count,
                                              allocSnap._disallowed._bytes,
                                              allocSnap._disallowed._peakRequest,
                                              allowed._count,
                                              allowed._bytes,
                                              allocSnap._unticketedWaits );
                    }
                    if ( !_output.empty() )
                    {
                        _output.append( "\n" );
                    }
                    _output.append( allocLine.c_str(), allocLine.size() );
                }
#               endif //DVD_ALLOCATION_TRACKING
            }
#       else //ENABLE_FUNCTION_PROFILING || DVD_ALLOCATION_TRACKING
            DIVIDE_UNUSED(context);
#       endif //ENABLE_FUNCTION_PROFILING || DVD_ALLOCATION_TRACKING
    }
} //namespace Divide
