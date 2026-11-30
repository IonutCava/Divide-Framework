

#include "Headers/PhysicsAPIWrapper.h"

#include "ECS/Components/Headers/TransformComponent.h"
#include "Core/Headers/RenderSmokeTest.h"

#include <chrono>

namespace Divide
{
    namespace
    {
        constexpr U32 g_maxPhysicsStepsPerFrame = 4u;
        /// Matches RenderPassManager::PERF_METRICS_LOG_INTERVAL so physics lines pair with the renderer's
        constexpr U32 g_perfMetricsLogInterval = 64u;
    }

    PhysicsAPIWrapper::PhysicsAPIWrapper( PlatformContext& context )
        : PlatformContextComponent( context )
    {
    }

    void PhysicsAPIWrapper::updateTimeStep(const U8 simulationFrameRate, const F32 simSpeed)
    {
        _simulationFrameRate = simulationFrameRate == 0u ? 1u : simulationFrameRate;
        _timeStepSec = 1.f / _simulationFrameRate;
        _simulationSpeed = simSpeed;
    }

    void PhysicsAPIWrapper::frameStarted(const U64 deltaTimeGameUS)
    {
        PROFILE_SCOPE_AUTO(Profiler::Category::Physics);

        _stepsThisFrame = 0u;

        const F32 simulatedStepSec = _timeStepSec * _simulationSpeed;
        if (simulatedStepSec <= 0.f)
        {
            return;
        }

        _accumulatorSec += Time::MicrosecondsToSeconds<F32>(deltaTimeGameUS);

        _stepsThisFrame = ConsumeFixedSteps(_accumulatorSec, _timeStepSec, g_maxPhysicsStepsPerFrame);
        if (_stepsThisFrame == 0u)
        {
            return;
        }

        const bool measure = RenderSmokeTest::PerfModeRequested();
        const auto stepStart = measure ? std::chrono::steady_clock::now() : std::chrono::steady_clock::time_point{};

        const U64 simulatedStepUS = Time::SecondsToMicroseconds<U64>(simulatedStepSec);
        for (U32 i = 0u; i < _stepsThisFrame; ++i)
        {
            frameStartedInternal(simulatedStepUS);
        }

        if (measure) [[unlikely]]
        {
            const U64 frameStepUS = to_U64(std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now() - stepStart).count());
            _perfStepUS += frameStepUS;
            _perfMaxFrameStepUS = std::max(_perfMaxFrameStepUS, frameStepUS);
            _perfSteps += _stepsThisFrame;
        }
    }

    void PhysicsAPIWrapper::recordPerfMetrics()
    {
        if (++_perfFrames < g_perfMetricsLogInterval)
        {
            return;
        }

        const PhysicsBodyCounts counts = bodyCounts();
        Console::printfn("[PerfMetrics] physics frames={} steps={} stepMS mean={:.3f} max={:.3f} bodies={} activeBodies={} syncMatch={} syncTeleport={} syncRebase={} writeBack={} writeSkipEdit={} writeSkipLocal={} writeSkipParent={} writeReparentFail={}",
                         _perfFrames,
                         _perfSteps,
                         Time::MicrosecondsToMilliseconds<D64>(_perfStepUS) / to_D64(_perfFrames),
                         Time::MicrosecondsToMilliseconds<D64>(_perfMaxFrameStepUS),
                         counts._bodies,
                         counts._activeBodies,
                         _perfSyncMatched,
                         _perfSyncTeleported,
                         _perfSyncRebased,
                         _perfWriteBackApplied,
                         _perfWriteBackSkippedEdit,
                         _perfWriteBackSkippedLocal,
                         _perfWriteBackSkippedParent,
                         _perfWriteBackReparentFail);

        _perfStepUS = 0u;
        _perfMaxFrameStepUS = 0u;
        _perfFrames = 0u;
        _perfSteps = 0u;
        _perfSyncMatched = 0u;
        _perfSyncTeleported = 0u;
        _perfSyncRebased = 0u;
        _perfWriteBackApplied = 0u;
        _perfWriteBackSkippedEdit = 0u;
        _perfWriteBackSkippedLocal = 0u;
        _perfWriteBackSkippedParent = 0u;
        _perfWriteBackReparentFail = 0u;
    }

    TransformValues PhysicsAPIWrapper::PendingLocalTransform(const TransformComponent& transform)
    {
        return Attorney::TransformComponentPhysics::pendingLocalValues(transform);
    }

    TransformValues PhysicsAPIWrapper::PendingWorldTransform(const TransformComponent& transform)
    {
        return Attorney::TransformComponentPhysics::pendingWorldValues(transform);
    }

    void PhysicsAPIWrapper::frameEnded(const U64 deltaTimeGameUS)
    {
        // Without a step, bodies are where frame start left them: writing back would only overwrite
        // scene edits made since (e.g. an undo while paused)
        if (_stepsThisFrame > 0u)
        {
            frameEndedInternal(deltaTimeGameUS);
        }

        // After write-back so sync/write-back outcome counters cover the same frames as step timing
        if (RenderSmokeTest::PerfModeRequested()) [[unlikely]]
        {
            recordPerfMetrics();
        }
    }

} //namespace Divide
