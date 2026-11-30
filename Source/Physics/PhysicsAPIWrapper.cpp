
#include "Headers/PhysicsAPIWrapper.h"

#include "ECS/Components/Headers/TransformComponent.h"
#include "Core/Headers/RenderSmokeTest.h"

#include <chrono>

namespace Divide
{
    namespace
    {
        /// Matches RenderPassManager::PERF_METRICS_LOG_INTERVAL so physics lines pair with the renderer's
        constexpr U32 g_perfMetricsLogInterval = 64u;
    }

    PhysicsAPIWrapper::PhysicsAPIWrapper( PlatformContext& context )
        : PlatformContextComponent( context )
    {
    }

    void PhysicsAPIWrapper::updateTimeStep([[maybe_unused]] const U8 simulationFrameRate, const F32 simSpeed)
    {
        _simulationSpeed = simSpeed;
    }

    void PhysicsAPIWrapper::noteSyncUS(const U64 syncUS) noexcept
    {
        _perfSyncUS += syncUS;
        _perfMaxSyncUS = std::max(_perfMaxSyncUS, syncUS);
    }

    void PhysicsAPIWrapper::fixedUpdate(const U64 fixedTickUS)
    {
        PROFILE_SCOPE_AUTO(Profiler::Category::Physics);

        if (_simulationSpeed <= 0.f || fixedTickUS == 0u)
        {
            return;
        }

        const F32 simulatedStepSec = Time::MicrosecondsToSeconds<F32>(fixedTickUS) * _simulationSpeed;
        if (simulatedStepSec <= 0.f)
        {
            return;
        }

        const bool measure = RenderSmokeTest::PerfModeRequested();
        const auto stepStart = measure ? std::chrono::steady_clock::now() : std::chrono::steady_clock::time_point{};

        const U64 simulatedStepUS = Time::SecondsToMicroseconds<U64>(simulatedStepSec);
        frameStartedInternal(simulatedStepUS);

        if (measure) [[unlikely]]
        {
            const U64 frameStepUS = to_U64(std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now() - stepStart).count());
            _perfStepUS += frameStepUS;
            _perfMaxFrameStepUS = std::max(_perfMaxFrameStepUS, frameStepUS);
            ++_perfSteps;
        }

        const auto writeBackStart = measure ? std::chrono::steady_clock::now() : std::chrono::steady_clock::time_point{};
        frameEndedInternal(simulatedStepUS);
        if (measure) [[unlikely]]
        {
            const U64 writeBackUS = to_U64(std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now() - writeBackStart).count());
            _perfWriteBackUS += writeBackUS;
            _perfMaxWriteBackUS = std::max(_perfMaxWriteBackUS, writeBackUS);
        }
    }

    void PhysicsAPIWrapper::presentEnded()
    {
        if (RenderSmokeTest::PerfModeRequested()) [[unlikely]]
        {
            recordPerfMetrics();
        }
    }

    void PhysicsAPIWrapper::recordPerfMetrics()
    {
        if (++_perfFrames < g_perfMetricsLogInterval)
        {
            return;
        }

        const PhysicsBodyCounts counts = bodyCounts();
        Console::printfn("[PerfMetrics] physics frames={} steps={} stepMS mean={:.3f} max={:.3f} syncMS mean={:.3f} max={:.3f} writeBackMS mean={:.3f} max={:.3f} bodies={} activeBodies={} bodyCap={} pairCap={} contactCap={} tempAllocatorMiB={} syncMatch={} syncTeleport={} syncRebase={} writeBack={} writeSkipEdit={} writeSkipLocal={} writeSkipParent={} writeReparentFail={}",
                         _perfFrames,
                         _perfSteps,
                         Time::MicrosecondsToMilliseconds<D64>(_perfStepUS) / to_D64(_perfFrames),
                         Time::MicrosecondsToMilliseconds<D64>(_perfMaxFrameStepUS),
                         Time::MicrosecondsToMilliseconds<D64>(_perfSyncUS) / to_D64(_perfFrames),
                         Time::MicrosecondsToMilliseconds<D64>(_perfMaxSyncUS),
                         Time::MicrosecondsToMilliseconds<D64>(_perfWriteBackUS) / to_D64(_perfFrames),
                         Time::MicrosecondsToMilliseconds<D64>(_perfMaxWriteBackUS),
                         counts._bodies,
                         counts._activeBodies,
                         counts._bodyCap,
                         counts._pairCap,
                         counts._contactCap,
                         counts._tempAllocatorMiB,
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
        _perfSyncUS = 0u;
        _perfMaxSyncUS = 0u;
        _perfWriteBackUS = 0u;
        _perfMaxWriteBackUS = 0u;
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

} //namespace Divide
