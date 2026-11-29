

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

        _stepsThisFrame = 0u;

        const F32 simulatedStepSec = _timeStepSec * _simulationSpeed;
        if (simulatedStepSec <= 0.f)
        {
            return;
        }

        _accumulatorSec += Time::MicrosecondsToSeconds<F32>(deltaTimeGameUS);

        _stepsThisFrame = ConsumeFixedSteps(_accumulatorSec, _timeStepSec, g_maxPhysicsStepsPerFrame);
        const U64 simulatedStepUS = Time::SecondsToMicroseconds<U64>(simulatedStepSec);
        for (U32 i = 0u; i < _stepsThisFrame; ++i)
        {
            frameStartedInternal(simulatedStepUS);
        }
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
        if (_stepsThisFrame == 0u)
        {
            return;
        }

        frameEndedInternal(deltaTimeGameUS);
    }

} //namespace Divide
