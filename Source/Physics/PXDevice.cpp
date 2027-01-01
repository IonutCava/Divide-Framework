

#include "Headers/PXDevice.h"

#include "Graphs/Headers/SceneNodeFwd.h"
#include "Physics/Jolt/Headers/Jolt.h"
#include "Physics/None/Headers/None.h"
#include "Utility/Headers/Localization.h"
#include "Core/Headers/Kernel.h"
#include "Core/Headers/PlatformContext.h"

#ifndef DVD_PHYSICS_API_FOUND_
#error "No physics library implemented!"
#endif

namespace Divide
{

    namespace
    {
        constexpr F32 g_maxSimSpeed = 1000.f;
    };

    PXDevice::PXDevice( PlatformContext& context ) noexcept
        : PhysicsAPIWrapper(context )
        , FrameListener( "PXDevice", context.kernel().frameListenerMgr(), 2u )
    {
    }

    PXDevice::~PXDevice()
    {
        closePhysicsAPI();
    }

    ErrorCode PXDevice::initPhysicsAPI( const F32 simSpeed )
    {
        DIVIDE_ASSERT( _api == nullptr, "PXDevice error: initPhysicsAPI called twice!" );
        switch ( _apiID )
        {
            case PhysicsAPI::Jolt:
            {
                _api = std::make_unique<PhysicsJolt>(_context);
            } break;
            case PhysicsAPI::None:
            {
                _api = std::make_unique<PhysicsNone>(_context);
            } break;

            default:
            case PhysicsAPI::COUNT:
            {
                Console::errorfn( LOCALE_STR( "ERROR_PFX_DEVICE_API" ) );
                return ErrorCode::PFX_NON_SPECIFIED;
            };
        };

        _simulationSpeed = CLAMPED( simSpeed, 0.f, g_maxSimSpeed );
        return _api->initPhysicsAPI( _simulationSpeed );
    }

    bool PXDevice::closePhysicsAPI()
    {
        if ( _api == nullptr )
        {
            return false;
        }

        Console::printfn( LOCALE_STR( "STOP_PHYSICS_INTERFACE" ) );
        const bool state = _api->closePhysicsAPI();
        _api.reset();

        return state;
    }

    void PXDevice::updateTimeStep( const F32 simSpeed )
    {
        PROFILE_SCOPE_AUTO( Profiler::Category::Physics );
        _simulationSpeed = CLAMPED( simSpeed, 0.f, g_maxSimSpeed );
    }

    U64 PXDevice::simulatedTickUS( const U64 gameTickUS ) const noexcept
    {
        return SimulatedTickMicroseconds( gameTickUS, _simulationSpeed );
    }

    void PXDevice::fixedUpdate( const U64 simulatedStepUS )
    {
        PROFILE_SCOPE_AUTO( Profiler::Category::Physics );
        _api->fixedUpdate( simulatedStepUS );
    }

    bool PXDevice::frameEnded( [[maybe_unused]] const FrameEvent& evt ) noexcept
    {
        PROFILE_SCOPE_AUTO( Profiler::Category::Physics );
        _api->presentEnded();
        return true;
    }

    void PXDevice::frameEndedInternal( [[maybe_unused]] const U64 deltaTimeGameUS ) noexcept
    {
    }

    bool PXDevice::frameStarted( [[maybe_unused]] const FrameEvent& evt )
    {
        return true;
    }

    void PXDevice::frameStartedInternal( [[maybe_unused]] const U64 deltaTimeGameUS )
    {
    }
    
    void PXDevice::idle()
    {
        PROFILE_SCOPE_AUTO( Profiler::Category::Physics );

        _api->idle();
    }

    bool PXDevice::initPhysicsScene( Scene& scene )
    {
        return _api->initPhysicsScene( scene );
    }

    bool PXDevice::destroyPhysicsScene( const Scene& scene )
    {
        return _api->destroyPhysicsScene( scene );
    }

    void PXDevice::applySceneSettings( const PhysicsSceneSettings& settings )
    {
        PROFILE_SCOPE_AUTO( Profiler::Category::Physics );
        if ( _api != nullptr )
        {
            _api->applySceneSettings( settings );
        }
    }

    void PXDevice::resetSimulationState()
    {
        PROFILE_SCOPE_AUTO( Profiler::Category::Physics );
        if ( _api != nullptr )
        {
            _api->resetSimulationState();
        }
    }

    PhysicsAsset* PXDevice::createRigidActor( SceneGraphNode* node, RigidBodyComponent& parentComp )
    {
        PROFILE_SCOPE_AUTO( Profiler::Category::Physics );
        return _api->createRigidActor( node, parentComp );
    }

    bool PXDevice::supportsRigidActor( const SceneGraphNode* node ) const
    {
        return _api->supportsRigidActor( node );
    }

    PhysicsCharacter* PXDevice::createCharacter( SceneGraphNode* node, CharacterControllerComponent& parentComp )
    {
        PROFILE_SCOPE_AUTO( Profiler::Category::Physics );
        return _api->createCharacter( node, parentComp );
    }

    PhysicsRagdoll_uptr PXDevice::createRagdoll( const PhysicsRagdollDescription& description )
    {
        return _api != nullptr ? _api->createRagdoll( description ) : nullptr;
    }

    bool PXDevice::applyImpulse( const SceneGraphNode& node, const float3& impulse, const float3& worldPoint )
    {
        return _api != nullptr && _api->applyImpulse( node, impulse, worldPoint );
    }

    U32 PXDevice::applyRadialImpulse( const float3& centre, const F32 radius, const F32 peakImpulse, const F32 maxSpeedChange )
    {
        return _api != nullptr ? _api->applyRadialImpulse( centre, radius, peakImpulse, maxSpeedChange ) : 0u;
    }

    bool PXDevice::setLinearVelocity( const SceneGraphNode& node, const float3& velocity )
    {
        return _api != nullptr && _api->setLinearVelocity( node, velocity );
    }

    bool PXDevice::beginDrag( const U8 slot, const SceneGraphNode& node, const float3& worldPoint )
    {
        return _api != nullptr && _api->beginDrag( slot, node, worldPoint );
    }

    void PXDevice::dragTarget( const U8 slot, const float3& target, const PhysicsDragMode mode )
    {
        if ( _api != nullptr )
        {
            _api->dragTarget( slot, target, mode );
        }
    }

    void PXDevice::endDrag( const U8 slot )
    {
        if ( _api != nullptr )
        {
            _api->endDrag( slot );
        }
    }

    bool PXDevice::dragGrabPoint( const U8 slot, float3& pointOut ) const
    {
        return _api != nullptr && _api->dragGrabPoint( slot, pointOut );
    }

    PhysicsCastResult PXDevice::castClosest( const PhysicsCast& query ) const
    {
        PROFILE_SCOPE_AUTO( Profiler::Category::Physics );
        return _api != nullptr ? _api->castClosest( query ) : PhysicsCastResult{};
    }

    PhysicsBodyCounts PXDevice::bodyCounts() const
    {
        return _api->bodyCounts();
    }

    void PXDevice::debugDraw( const float3& cameraPosition, const bool allColliders, GFX::CommandBuffer& bufferInOut, GFX::MemoryBarrierCommand& memCmdInOut )
    {
        if ( _api != nullptr )
        {
            _api->debugDraw( cameraPosition, allColliders, bufferInOut, memCmdInOut );
        }
    }

    PhysicsQueryStatus PXDevice::intersect( const Ray& intersectionRay,
                                            const float2 range,
                                            vector<SGNRayResult>& intersectionsOut,
                                            PhysicsRayQueryScratch& scratch,
                                            const PhysicsQueryScope scope ) const
    {
        PROFILE_SCOPE_AUTO( Profiler::Category::Physics );
        if (_api == nullptr)
        {
            intersectionsOut.clear();
            return PhysicsQueryStatus::UNAVAILABLE;
        }
        return _api->intersect( intersectionRay, range, intersectionsOut, scratch, scope );
    }
} //namespace Divide
