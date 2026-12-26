

#include "Headers/EnvironmentProbeComponent.h"
#include "Headers/TransformComponent.h"

#include "Core/Headers/Kernel.h"

#include "Graphs/Headers/SceneGraph.h"
#include "Scenes/Headers/Scene.h"
#include "Core/Headers/PlatformContext.h"
#include "Managers/Headers/RenderPassManager.h"
#include "Managers/Headers/ProjectManager.h"
#include "Platform/Video/Headers/GFXDevice.h"
#include "Rendering/Camera/Headers/Camera.h"
#include "Scenes/Headers/SceneEnvironmentProbePool.h"
#include "Graphs/Headers/SceneGraphNode.h"

namespace Divide {

DVD_INSTANTIATE_SGN_COMPONENT_NODE_OPS(EnvironmentProbeComponent);

namespace TypeUtil {
    const char* EnvProveUpdateTypeToString(const EnvironmentProbeComponent::UpdateType type) noexcept {
        return EnvironmentProbeComponent::Names::updateType[to_base(type)];
    }

    EnvironmentProbeComponent::UpdateType StringToEnvProveUpdateType(const char* name) noexcept {
        for (U8 i = 0; i < to_U8(EnvironmentProbeComponent::UpdateType::COUNT); ++i) {
            if (strcmp(name, EnvironmentProbeComponent::Names::updateType[i]) == 0) {
                return static_cast<EnvironmentProbeComponent::UpdateType>(i);
            }
        }

        return EnvironmentProbeComponent::UpdateType::COUNT;
    }
}

EnvironmentProbeComponent::EnvironmentProbeComponent(SceneGraphNode* sgn, PlatformContext& context)
    : BaseComponentType<EnvironmentProbeComponent, ComponentType::ENVIRONMENT_PROBE>(sgn, context),
      GUIDWrapper()
{
    Scene& parentScene = sgn->sceneGraph()->parentScene();

    LightingVolumeSettings::RegisterFields(editorComponent(), _settings, [this]() { updateBox(); });

    EditorComponentField updateRateField = {};
    updateRateField._name = "Reflection Update Rate";
    updateRateField._tooltip = "Capture reflections every Nth frame. Only used by the On Rate update type";
    updateRateField._data = &_updateRate;
    updateRateField._type = EditorComponentFieldType::PUSH_TYPE;
    updateRateField._readOnly = false;
    updateRateField._range = { 0.f, Config::TARGET_FRAME_RATE };
    updateRateField._basicType = PushConstantType::UINT;
    updateRateField._basicTypeSize = PushConstantSize::BYTE;

    editorComponent().registerField(MOV(updateRateField));

    EditorComponentField updateTypeField = {};
    updateTypeField._name = "Reflection Update Type";
    updateTypeField._tooltip = "When to capture reflections again";
    updateTypeField._type = EditorComponentFieldType::DROPDOWN_TYPE;
    updateTypeField._basicType = PushConstantType::UINT;
    updateTypeField._readOnly = false;
    updateTypeField._range = { 0u, to_U32(UpdateType::COUNT) };
    updateTypeField._dataGetter = [this](void* dataOut, [[maybe_unused]] void* user_data)
    {
        *static_cast<U32*>(dataOut) = to_U32(updateType());
    };
    updateTypeField._dataSetter = [this](const void* data, [[maybe_unused]] void* user_data) noexcept
    {
        updateType(static_cast<UpdateType>(*static_cast<const U32*>(data)));
    };
    updateTypeField._displayNameGetter = [](const U32 index, [[maybe_unused]] void* user_data) noexcept
    {
        return TypeUtil::EnvProveUpdateTypeToString(static_cast<UpdateType>(index));
    };

    editorComponent().registerField(MOV(updateTypeField));

    EditorComponentField updateProbeNowButton = {};
    updateProbeNowButton._name = "Update Reflections Now";
    updateProbeNowButton._tooltip = "Capture reflections again";
    updateProbeNowButton._type = EditorComponentFieldType::BUTTON;
    updateProbeNowButton._readOnly = false;
    editorComponent().registerField(MOV(updateProbeNowButton));

    EditorComponentField showBoxField = {};
    showBoxField._name = "Show Box";
    showBoxField._tooltip = "Draw the box even when it is not selected";
    showBoxField._data = &_showBox;
    showBoxField._type = EditorComponentFieldType::PUSH_TYPE;
    showBoxField._readOnly = false;
    showBoxField._basicType = PushConstantType::BOOL;

    editorComponent().registerField(MOV(showBoxField));

    editorComponent().onChangedCbk([this](std::string_view field) {
        if (field == "Update Reflections Now") {
            dirty(true);
            queueRefresh();
        }
    });

    updateBox();
    Attorney::SceneEnvironmentProbeComponent::registerProbe(&parentScene, this);
    enabled(true);
}

EnvironmentProbeComponent::~EnvironmentProbeComponent()
{
    if ( updateType() == UpdateType::ALWAYS )
    {
        SceneEnvironmentProbePool::UnlockSlice( rtLayerIndex() );
    }
    Attorney::SceneEnvironmentProbeComponent::unregisterProbe(&_parentSGN->sceneGraph()->parentScene(), this);
    enabled(false);
}

SceneGraphNode* EnvironmentProbeComponent::findNodeToIgnore() const noexcept
{
    //If we are not a root-level probe. Avoid rendering our parent and children into the reflection
    if (parentSGN()->parent() != nullptr)
    {
        SceneGraphNode* parent = parentSGN()->parent();
        while (parent != nullptr)
        {
            if ( parent->getNode().type() != SceneNodeType::TYPE_TRANSFORM)
            {
                return parent;
            }

            parent = parent->parent();
        }
    }

    return nullptr;
}

bool EnvironmentProbeComponent::checkCollisionAndQueueUpdate(const BoundingSphere& sphere) noexcept {
    if (!dirty() && updateType() == UpdateType::ON_DIRTY && _box.distance(sphere._sphere.center) <= sphere._sphere.radius) {
        dirty(true);
    }

    return dirty();
}

bool EnvironmentProbeComponent::refresh(GFX::CommandBuffer& bufferInOut, GFX::MemoryBarrierCommand& memCmdInOut) {
    constexpr F32 NEAR_PLANE = 0.01f;
    const F32 farPlane = _box.halfExtents().length();
    if ( !reflects() || !dirty() || farPlane <= NEAR_PLANE )
    {
        return false;
    }

    if ( updateType() == UpdateType::ALWAYS )
    {
        if ( SceneEnvironmentProbePool::LayerPending( rtLayerIndex() ) )
        {
            return false;
        }
    }
    else
    {
        const U16 layer = SceneEnvironmentProbePool::AllocateSlice( false, poolIndex(), getGUID() );
        if ( layer == Config::MAX_REFLECTIVE_PROBES_PER_PASS )
        {
            return false;
        }
        rtLayerIndex( layer );
    }

    dirty( false );
    _queueRefresh = false;

    auto cmd = GFX::EnqueueCommand<GFX::BeginDebugScopeCommand>(bufferInOut);
    Util::StringFormatTo( cmd->_scopeName, "EnvironmentProbePass Id: [ {} ]", rtLayerIndex() ),
    cmd->_scopeId = rtLayerIndex();

    RenderPassParams params
    {
        ._sourceNode = findNodeToIgnore(),
        ._target = SceneEnvironmentProbePool::ReflectionTarget()._targetID,
        ._stagePass =
        { 
            ._stage = RenderStage::REFLECTION,
            ._passType = RenderPassType::COUNT,
            ._index = rtLayerIndex(),
            ._variant = static_cast<RenderStagePass::VariantType>(ReflectorType::CUBE)
        },
    };

    params._targetDescriptorPrePass._drawMask[to_base( RTColourAttachmentSlot::SLOT_0 )] = false;
    params._clearDescriptorPrePass[RT_DEPTH_ATTACHMENT_IDX] = DEFAULT_DEPTH_CLEAR_ENTRY;
    params._targetDescriptorMainPass._drawMask[to_base( RTColourAttachmentSlot::SLOT_0 )] = true;
    params._clearDescriptorMainPass[to_base( RTColourAttachmentSlot::SLOT_0 )] = { DefaultColours::BLUE, true };
    params._drawMask &= ~(1u << to_base( RenderPassParams::Flags::DRAW_TRANSLUCENT_NODES ));

    SceneEnvironmentProbePool::TrackCapture( params, getGUID() );
    _context.gfx().generateCubeMap(params,
                                   rtLayerIndex(),
                                   _box.position(),
                                   float2(NEAR_PLANE, farPlane),
                                   bufferInOut,
                                   memCmdInOut);
 

    GFX::EnqueueCommand<GFX::EndDebugScopeCommand>(bufferInOut);

    SceneEnvironmentProbePool::ProcessEnvironmentMap( rtLayerIndex(), getGUID() );
    _lastCaptureFrame = GFXDevice::FrameCount();

    _currentUpdateCall = 0;
    return true;
}

bool EnvironmentProbeComponent::enabled() const
{
    return Parent::enabled();
}

void EnvironmentProbeComponent::enabled( const bool state )
{
    // Disabled probes lose their published layer, even for one-shot captures.
    if ( NeedsCaptureOnEnable( Parent::enabled(), state ) )
    {
        dirty( true );
    }
    Parent::enabled( state );
}

void EnvironmentProbeComponent::poolIndex(const U16 index) noexcept {
    _poolIndex = index;
}

void EnvironmentProbeComponent::size(const float3& metres)
{
    if (_settings.size(metres))
    {
        updateBox();
    }
}

void EnvironmentProbeComponent::updateBox()
{
    const TransformComponent* transform = _parentSGN->get<TransformComponent>();
    if (transform == nullptr)
    {
        return;
    }
    const quatf orientation = transform->getWorldOrientation();
    const OBB box = LightingVolumeBox(_settings.size(), { ._orientation = orientation, ._translation = transform->getWorldPosition(), ._scale = transform->getWorldScale() });
    // A broken transform keeps the last box
    if ( !std::isfinite( box.halfExtents().length() + box.position().length() ) )
    {
        return;
    }
    _orientation = orientation;
    _box = box;
    dirty( true );
}

void EnvironmentProbeComponent::updateType(const UpdateType type) {
    if (updateType() == type){
        return;
    }

    if (updateType() == UpdateType::ALWAYS && rtLayerIndex() < Config::MAX_REFLECTIVE_PROBES_PER_PASS )
    {
        // Release slice if we switch to on-demand updates
        SceneEnvironmentProbePool::UnlockSlice(rtLayerIndex());
    }

    _updateType = type;
    if (type == UpdateType::ALWAYS)
    {
        const U16 newSlice = SceneEnvironmentProbePool::AllocateSlice( true, poolIndex(), getGUID() );
        if (newSlice < Config::MAX_REFLECTIVE_PROBES_PER_PASS )
        {
            rtLayerIndex(newSlice);
        }
        else
        {
            // No persistent slice was acquired, so there is nothing to unlock.
            _updateType = UpdateType::ON_DIRTY;
        }
    }
}

F32 EnvironmentProbeComponent::distanceSqTo(const float3& pos) const noexcept
{
    return _box.position().distanceSquared(pos);
}

void EnvironmentProbeComponent::OnData(const ECS::CustomEvent& data)
{
    SGNComponent::OnData(data);

    if (data._type == ECS::CustomEvent::Type::TransformUpdated)
    {
        updateBox();
    }
    else if (data._type == ECS::CustomEvent::Type::EntityFlagChanged)
    {
        const SceneGraphNode::Flags flag = static_cast<SceneGraphNode::Flags>(data._flag);
        if (flag == SceneGraphNode::Flags::SELECTED)
        {
            _drawImpostor = data._dataPair._first == 1u;
        }
    }
}

void EnvironmentProbeComponent::loadFromXML(const XML::Node& pt)
{
    SGNComponent::loadFromXML(pt);
    updateBox();
    dirty( true );
}

} //namespace Divide
