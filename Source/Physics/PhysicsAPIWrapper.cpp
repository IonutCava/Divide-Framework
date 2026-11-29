

#include "Headers/PhysicsAPIWrapper.h"

#include "ECS/Components/Headers/TransformComponent.h"

namespace Divide
{
    namespace
    {
        constexpr U32 g_maxPhysicsStepsPerFrame = 4u;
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

        const F32 simulatedStepSec = _timeStepSec * _simulationSpeed;
        if (simulatedStepSec <= 0.f)
        {
            return;
        }

        _accumulatorSec += Time::MicrosecondsToSeconds<F32>(deltaTimeGameUS);

        const U32 steps = ConsumeFixedSteps(_accumulatorSec, _timeStepSec, g_maxPhysicsStepsPerFrame);
        const U64 simulatedStepUS = Time::SecondsToMicroseconds<U64>(simulatedStepSec);
        for (U32 i = 0u; i < steps; ++i)
        {
            frameStartedInternal(simulatedStepUS);
        }
    }

    TransformValues PhysicsAPIWrapper::PendingWorldTransform(const TransformComponent& transform)
    {
        return Attorney::TransformComponentPhysics::pendingWorldValues(transform);
    }

    void PhysicsAPIWrapper::frameEnded(const U64 deltaTimeGameUS)
    {
        frameEndedInternal(deltaTimeGameUS);
    }

} //namespace Divide
