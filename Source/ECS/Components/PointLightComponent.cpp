

#include "Headers/PointLightComponent.h"
#include "Headers/TransformComponent.h"

#include "Core/Headers/PlatformContext.h"
#include "Platform/Video/Headers/GFXDevice.h"
#include "Managers/Headers/ProjectManager.h"
#include "Graphs/Headers/SceneGraph.h"
#include "Graphs/Headers/SceneGraphNode.h"

namespace Divide {

DVD_INSTANTIATE_SGN_COMPONENT_NODE_OPS(PointLightComponent);

void RectangleEmitter::registerFields(EditorComponent& component)
{
    EditorComponentField shape = {};
    shape._name = "Rectangular";
    shape._data = &_enabled;
    shape._type = EditorComponentFieldType::PUSH_TYPE;
    shape._readOnly = false;
    shape._basicType = PushConstantType::BOOL;
    component.registerField(MOV(shape));

    EditorComponentField size = {};
    size._name = "Rectangle Size";
    size._data = &_size;
    size._type = EditorComponentFieldType::PUSH_TYPE;
    size._readOnly = false;
    size._basicType = PushConstantType::VEC2;
    size._range = { 0.001f, 1000.f };
    component.registerField(MOV(size));

    EditorComponentField radianceField = {};
    radianceField._name = "Radiance";
    radianceField._data = &_radiance;
    radianceField._type = EditorComponentFieldType::PUSH_TYPE;
    radianceField._readOnly = false;
    radianceField._basicType = PushConstantType::FLOAT;
    radianceField._range = { 0.f, 10000.f };
    component.registerField(MOV(radianceField));
}

PointLightComponent::PointLightComponent(SceneGraphNode* sgn, PlatformContext& context)
     : BaseComponentType<PointLightComponent, ComponentType::POINT_LIGHT>(sgn, context)
     , Light(sgn, 20.0f, LightType::POINT, *sgn->sceneGraph()->parentScene().lightPool())
{
    _shadowProperties._lightDetails.z = 0.025f;

    registerFields(editorComponent());
    _rectangle.registerFields(editorComponent());
    updateEmitterAxes(*sgn->get<TransformComponent>());

    Attorney::SceneNodeLightComponent::setBounds(sgn->getNode(), BoundingBox(float3(-10.0f), float3(10.0f)));

    _directionCache.set(VECTOR3_ZERO);
}

void PointLightComponent::updateEmitterAxes(const TransformComponent& transform)
{
    _emitterNormal = transform.getWorldDirection();
    _emitterRight = transform.getWorldDirection(WORLD_X_AXIS);
}

void PointLightComponent::OnData(const ECS::CustomEvent& data) {
    SGNComponent::OnData(data);

    if (data._type == ECS::CustomEvent::Type::TransformUpdated) {
        updateCache(data);
        if (data._flag & to_U32(TransformType::ROTATION))
        {
            updateEmitterAxes(*static_cast<TransformComponent*>(data._sourceCmp));
        }
    } else if (data._type == ECS::CustomEvent::Type::EntityFlagChanged) {
        const SceneGraphNode::Flags flag = static_cast<SceneGraphNode::Flags>(data._flag);
        if (flag == SceneGraphNode::Flags::SELECTED) {
            _drawImpostor = data._dataPair._first == 1u;
        }
    }
}

} //namespace Divide
