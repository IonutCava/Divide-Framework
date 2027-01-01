

#include "Headers/ECSManager.h"
#include "Headers/CharacterControllerSystem.h"
#include "Headers/EnvironmentProbeSystem.h"
#include "Headers/NavigationSystem.h"
#include "Headers/RigidBodySystem.h"

#include "ECS/Systems/Headers/AnimationSystem.h"
#include "ECS/Systems/Headers/BoundsSystem.h"
#include "ECS/Systems/Headers/DecalSystem.h"
#include "ECS/Systems/Headers/HeatHazeSystem.h"
#include "ECS/Systems/Headers/RenderingSystem.h"
#include "ECS/Systems/Headers/SelectionSystem.h"
#include "ECS/Systems/Headers/TransformSystem.h"
#include "ECS/Systems/Headers/DirectionalLightSystem.h"
#include "ECS/Systems/Headers/PointLightSystem.h"
#include "ECS/Systems/Headers/SpotLightSystem.h"

#include "ECS/Components/Headers/IKComponent.h"
#include "ECS/Components/Headers/NetworkingComponent.h"
#include "ECS/Components/Headers/RagdollComponent.h"
#include "ECS/Components/Headers/ScriptComponent.h"
#include "ECS/Components/Headers/SelectionComponent.h"
#include "ECS/Components/Headers/UnitComponent.h"

#include "Utility/Headers/Localization.h"

#include <ECS/SystemManager.h>

namespace Divide {
    /// Each system writes an entry per node, so adding a system changes the layout
    constexpr U16 BYTE_BUFFER_VERSION = 3u;

#define STUB_SYSTEM(Name) \
    class Name##System final : public ECSSystem<Name##System, Name##Component> {\
        public: explicit Name##System(ECS::ECSEngine& parentEngine) : ECSSystem(parentEngine) {}\
    }

STUB_SYSTEM(IK);
STUB_SYSTEM(Networking);
STUB_SYSTEM(Ragdoll);
STUB_SYSTEM(Script);
STUB_SYSTEM(Unit);

ECSManager::ECSManager(PlatformContext& context, ECS::ECSEngine& engine)
    : PlatformContextComponent(context),
      _ecsEngine(engine)
{
    auto* TSys = _ecsEngine.GetSystemManager()->AddSystem<TransformSystem>(_ecsEngine, _context);
    auto* ASys = _ecsEngine.GetSystemManager()->AddSystem<AnimationSystem>(_ecsEngine, _context);
    auto* RSys = _ecsEngine.GetSystemManager()->AddSystem<RenderingSystem>(_ecsEngine, _context);
    auto* BSys = _ecsEngine.GetSystemManager()->AddSystem<BoundsSystem>(_ecsEngine, _context);
    auto* PlSys = _ecsEngine.GetSystemManager()->AddSystem<PointLightSystem>(_ecsEngine, _context);
    auto* SlSys = _ecsEngine.GetSystemManager()->AddSystem<SpotLightSystem>(_ecsEngine, _context);
    auto* DlSys = _ecsEngine.GetSystemManager()->AddSystem<DirectionalLightSystem>(_ecsEngine, _context);
    auto* IKSys = _ecsEngine.GetSystemManager()->AddSystem<IKSystem>(_ecsEngine);
    auto* NavSys = _ecsEngine.GetSystemManager()->AddSystem<NavigationSystem>(_ecsEngine, _context);
    auto* NetSys = _ecsEngine.GetSystemManager()->AddSystem<NetworkingSystem>(_ecsEngine);
    auto* RagSys = _ecsEngine.GetSystemManager()->AddSystem<RagdollSystem>(_ecsEngine);
    auto* RBSys = _ecsEngine.GetSystemManager()->AddSystem<RigidBodySystem>(_ecsEngine, _context);
    auto* CCSys = _ecsEngine.GetSystemManager()->AddSystem<CharacterControllerSystem>(_ecsEngine, _context);
    auto* ScpSys = _ecsEngine.GetSystemManager()->AddSystem<ScriptSystem>(_ecsEngine);
    auto* SelSys = _ecsEngine.GetSystemManager()->AddSystem<SelectionSystem>(_ecsEngine, _context);
    auto* UnitSys = _ecsEngine.GetSystemManager()->AddSystem<UnitSystem>(_ecsEngine);
    auto* ProbeSys = _ecsEngine.GetSystemManager()->AddSystem<EnvironmentProbeSystem>(_ecsEngine, _context);
    auto* DecalSys = _ecsEngine.GetSystemManager()->AddSystem<DecalSystem>(_ecsEngine);
    auto* HazeSys = _ecsEngine.GetSystemManager()->AddSystem<HeatHazeSystem>(_ecsEngine, _context);
    
    ASys->AddDependencies(TSys);
    BSys->AddDependencies(ASys);
    RSys->AddDependencies(TSys);
    RSys->AddDependencies(BSys);
    DlSys->AddDependencies(BSys);
    PlSys->AddDependencies(DlSys);
    SlSys->AddDependencies(PlSys);
    IKSys->AddDependencies(ASys);
    UnitSys->AddDependencies(TSys);
    NavSys->AddDependencies(UnitSys);
    RagSys->AddDependencies(ASys);
    RBSys->AddDependencies(RagSys);
    CCSys->AddDependencies(RBSys);
    NetSys->AddDependencies(RBSys);
    ScpSys->AddDependencies(UnitSys);
    SelSys->AddDependencies(UnitSys);
    ProbeSys->AddDependencies(UnitSys);
    DecalSys->AddDependencies(TSys);
    HazeSys->AddDependencies(TSys);

    _ecsEngine.GetSystemManager()->UpdateSystemWorkOrder();
}

void ECSManager::invalidateComponentCaches()
{
    _ecsEngine.GetSystemManager()->ForEachSystem(
        []( ECS::ISystem* system )
        {
            static_cast<ECSSerializerProxy&>( system->GetSerializer() ).invalidateComponentCache();
            return true;
        } );
}

bool ECSManager::saveCache(const SceneGraphNode* sgn, ByteBuffer& outputBuffer) const
{
    outputBuffer << BYTE_BUFFER_VERSION;

    const auto saveSystemCache = [sgn, &outputBuffer](ECS::ISystem* system)
    {
        ECSSerializerProxy& serializer = static_cast<ECSSerializerProxy&>(system->GetSerializer());
        const size_t block = outputBuffer.beginBlock();
        if (!serializer.saveCache(sgn, outputBuffer))
        {
            Console::errorfn(LOCALE_STR("ECS_SAVE_ERROR"), system->GetSystemTypeName());
        }

        outputBuffer.endBlock(block);
        return true;
    };


    _ecsEngine.GetSystemManager()->ForEachSystem(saveSystemCache);
    return true;
}

bool ECSManager::loadCache(SceneGraphNode* sgn, ByteBuffer& inputBuffer) const
{
    auto tempVer = decltype(BYTE_BUFFER_VERSION){0};
    inputBuffer >> tempVer;
    if (tempVer == BYTE_BUFFER_VERSION)
    {
        bool complete = true;
        const auto loadSystemCache = [sgn, &inputBuffer, &complete](ECS::ISystem* system)
        {
            size_t blockEnd = 0u;
            if (!complete || !inputBuffer.readBlock(blockEnd))
            {
                complete = false;
                return false;
            }

            // A system writes only its version for a node without its component. The node may have gained the component since
            const bool hasState = blockEnd - inputBuffer.rpos() > sizeof(BYTE_BUFFER_VERSION_ECS_MANAGER);
            ECSSerializerProxy& serializer = static_cast<ECSSerializerProxy&>(system->GetSerializer());
            if (hasState && !serializer.loadCache(sgn, inputBuffer))
            {
                Console::errorfn(LOCALE_STR("ECS_LOAD_ERROR"), system->GetSystemTypeName());
            }
            DIVIDE_UNUSED(inputBuffer.rpos(blockEnd));
            return true;
        };

        _ecsEngine.GetSystemManager()->ForEachSystem(loadSystemCache);
        return complete;
    }

    return false;
}

bool ECSManager::dropSavedTransformEdit(ByteBuffer& bufferInOut) const
{
    auto version = decltype(BYTE_BUFFER_VERSION){0};
    bufferInOut >> version;
    if (version != BYTE_BUFFER_VERSION)
    {
        return false;
    }

    bool dropped = false;
    const ECS::ISystem* transforms = _ecsEngine.GetSystemManager()->GetSystem<TransformSystem>();
    _ecsEngine.GetSystemManager()->ForEachSystem([&bufferInOut, &dropped, transforms](const ECS::ISystem* system)
    {
        size_t blockEnd = 0u;
        if (!bufferInOut.readBlock(blockEnd))
        {
            return false;
        }

        const bool hasState = blockEnd - bufferInOut.rpos() > sizeof(BYTE_BUFFER_VERSION_ECS_MANAGER);
        if (system == transforms && hasState)
        {
            dropped = TransformSystem::DropSavedEdit(bufferInOut);
        }
        DIVIDE_UNUSED(bufferInOut.rpos(blockEnd));
        return true;
    });
    return dropped;
}

void ECSManager::onSceneFileWriteEnd(const std::span<const XML::WrittenNode> writtenNodes)
{
    if (TransformSystem* transforms = _ecsEngine.GetSystemManager()->GetSystem<TransformSystem>())
    {
        transforms->onSceneFileWriteEnd(writtenNodes);
    }
}

bool ECSManager::hasTransformEdits()
{
    TransformSystem* transforms = _ecsEngine.GetSystemManager()->GetSystem<TransformSystem>();
    return transforms != nullptr && transforms->hasEdits();
}

void ECSManager::sceneActive(const bool state)
{
    if (RigidBodySystem* rigidBodies = _ecsEngine.GetSystemManager()->GetSystem<RigidBodySystem>())
    {
        rigidBodies->sceneActive(state);
    }
    if (CharacterControllerSystem* characters = _ecsEngine.GetSystemManager()->GetSystem<CharacterControllerSystem>())
    {
        characters->sceneActive(state);
    }
}

void ECSManager::onSimulationBegin()
{
    if ( AnimationSystem* animation = _ecsEngine.GetSystemManager()->GetSystem<AnimationSystem>() )
    {
        animation->onSimulationBegin();
    }
}

void ECSManager::resetAnimationPlayback()
{
    if ( AnimationSystem* animation = _ecsEngine.GetSystemManager()->GetSystem<AnimationSystem>() )
    {
        animation->onSimulationReset();
    }
}

void ECSManager::resetPhysics()
{
    if ( RigidBodySystem* rigidBodies = _ecsEngine.GetSystemManager()->GetSystem<RigidBodySystem>() )
    {
        rigidBodies->onSimulationReset();
    }
    if ( CharacterControllerSystem* characters = _ecsEngine.GetSystemManager()->GetSystem<CharacterControllerSystem>() )
    {
        characters->onSimulationReset();
    }
}

void ECSManager::resolveTransformsNow()
{
    if ( TransformSystem* transforms = _ecsEngine.GetSystemManager()->GetSystem<TransformSystem>() )
    {
        transforms->resolveAndSnapAll();
    }
    if ( BoundsSystem* bounds = _ecsEngine.GetSystemManager()->GetSystem<BoundsSystem>() )
    {
        bounds->resolveDirtyBounds();
    }
}

} //namespace Divide
