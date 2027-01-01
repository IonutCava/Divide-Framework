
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

    void PhysicsAPIWrapper::noteSyncUS(const U64 syncUS) noexcept
    {
        _perfSync.addTick(syncUS);
    }

    PhysicsRagdoll_uptr PhysicsAPIWrapper::createRagdoll( [[maybe_unused]] const PhysicsRagdollDescription& description )
    {
        return nullptr;
    }

    void PhysicsAPIWrapper::noteStepUS(const U64 stepUS) noexcept
    {
        _perfStep.addTick(stepUS);
    }

    PhysicsCharacter* PhysicsAPIWrapper::createCharacter([[maybe_unused]] SceneGraphNode* node, [[maybe_unused]] CharacterControllerComponent& parentComp)
    {
        return nullptr;
    }

    bool PhysicsAPIWrapper::applyImpulse([[maybe_unused]] const SceneGraphNode& node, [[maybe_unused]] const float3& impulse, [[maybe_unused]] const float3& worldPoint)
    {
        return false;
    }

    U32 PhysicsAPIWrapper::applyRadialImpulse([[maybe_unused]] const float3& centre, [[maybe_unused]] const F32 radius, [[maybe_unused]] const F32 peakImpulse, [[maybe_unused]] const F32 maxSpeedChange)
    {
        return 0u;
    }

    bool PhysicsAPIWrapper::setLinearVelocity([[maybe_unused]] const SceneGraphNode& node, [[maybe_unused]] const float3& velocity)
    {
        return false;
    }

    bool PhysicsAPIWrapper::beginDrag([[maybe_unused]] const U8 slot, [[maybe_unused]] const SceneGraphNode& node, [[maybe_unused]] const float3& worldPoint)
    {
        return false;
    }

    void PhysicsAPIWrapper::dragTarget([[maybe_unused]] const U8 slot, [[maybe_unused]] const float3& target, [[maybe_unused]] const PhysicsDragMode mode)
    {
    }

    void PhysicsAPIWrapper::endDrag([[maybe_unused]] const U8 slot)
    {
    }

    bool PhysicsAPIWrapper::dragGrabPoint([[maybe_unused]] const U8 slot, [[maybe_unused]] float3& pointOut) const
    {
        return false;
    }

    PhysicsCastResult PhysicsAPIWrapper::castClosest( [[maybe_unused]] const PhysicsCast& query ) const
    {
        return {};
    }

    void PhysicsAPIWrapper::fixedUpdate(const U64 simulatedStepUS)
    {
        PROFILE_SCOPE_AUTO(Profiler::Category::Physics);

        if (simulatedStepUS == 0u)
        {
            return;
        }

        _isStepping = true;
        SCOPE_EXIT { _isStepping = false; };

        const bool measure = RenderSmokeTest::PerfModeRequested();
        const auto stepStart = measure ? std::chrono::steady_clock::now() : std::chrono::steady_clock::time_point{};

        frameStartedInternal(simulatedStepUS);

        if (measure) [[unlikely]]
        {
            _perfStep.addTick(to_U64(std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now() - stepStart).count()));
            ++_perfSteps;
        }

        const auto writeBackStart = measure ? std::chrono::steady_clock::now() : std::chrono::steady_clock::time_point{};
        frameEndedInternal(simulatedStepUS);
        if (measure) [[unlikely]]
        {
            _perfWriteBack.addTick(to_U64(std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now() - writeBackStart).count()));
        }
    }

    void PhysicsAPIWrapper::presentEnded()
    {
        if (RenderSmokeTest::PerfModeRequested()) [[unlikely]]
        {
            _perfStep.endPresent();
            _perfSync.endPresent();
            _perfWriteBack.endPresent();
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
        Console::printfn("[PerfMetrics] physics frames={} steps={} stepMS mean={:.3f} max={:.3f} syncMS mean={:.3f} max={:.3f} writeBackMS mean={:.3f} max={:.3f} bodies={} activeBodies={} bodyCap={} pairCap={} contactCap={} tempAllocatorMiB={} syncMatch={} syncTeleport={} syncRebase={} writeBack={} writeSkipEdit={} writeSkipLocal={} writeSkipParent={} writeReparentFail={} fluidVolumes={} buoyant={} characters={} grounded={} charContactOverflow={} charContactReject={}",
                         _perfFrames,
                         _perfSteps,
                         Time::MicrosecondsToMilliseconds<D64>(_perfStep._totalUS) / to_D64(_perfFrames),
                         Time::MicrosecondsToMilliseconds<D64>(_perfStep._maxPresentUS),
                         Time::MicrosecondsToMilliseconds<D64>(_perfSync._totalUS) / to_D64(_perfFrames),
                         Time::MicrosecondsToMilliseconds<D64>(_perfSync._maxPresentUS),
                         Time::MicrosecondsToMilliseconds<D64>(_perfWriteBack._totalUS) / to_D64(_perfFrames),
                         Time::MicrosecondsToMilliseconds<D64>(_perfWriteBack._maxPresentUS),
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
                         _perfWriteBackReparentFail,
                         counts._fluidVolumes,
                         _perfBuoyantBodies,
                         counts._characters,
                         counts._groundedCharacters,
                         _perfCharacterContactOverflow,
                         _perfCharacterContactReject);

        _perfStep.resetWindow();
        _perfSync.resetWindow();
        _perfWriteBack.resetWindow();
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
        _perfBuoyantBodies = 0u;
        _perfCharacterContactOverflow = 0u;
        _perfCharacterContactReject = 0u;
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
