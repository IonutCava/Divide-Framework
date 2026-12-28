// Copyright (c) 2026 DIVIDE-Studio
// Copyright (c) 2009-2026 Ionut Cava

#include "Headers/DirectionalLightComponent.h"

#include "Core/Headers/Configuration.h"
#include "Core/Headers/PlatformContext.h"
#include "ECS/Components/Headers/TransformComponent.h"
#include "Environment/Sky/Headers/Sun.h"
#include "Graphs/Headers/SceneGraph.h"
#include "Graphs/Headers/SceneGraphNode.h"
#include "Managers/Headers/ProjectManager.h"
#include "Platform/Video/Headers/GFXDevice.h"
#include "Rendering/Lighting/Headers/ShadowPassState.h"

namespace Divide {

DVD_INSTANTIATE_SGN_COMPONENT_NODE_OPS(DirectionalLightComponent);

namespace {
    constexpr F32 g_defaultLightDistance = 500.0f;
}

DirectionalLightComponent::DirectionalLightComponent(SceneGraphNode* sgn, PlatformContext& context)
    : BaseComponentType<DirectionalLightComponent, ComponentType::DIRECTIONAL_LIGHT>(sgn, context), 
      Light(sgn, g_defaultLightDistance, LightType::DIRECTIONAL, *sgn->sceneGraph()->parentScene().lightPool())
{
    _shadowDetails.z = 0.00001f;
    // Must match the layers the shadow maps reserve per light, and split data lives in fixed per-light arrays.
    const U8 splitCount = context.config().rendering.shadowMapping.csm.splitCount;
    csmSplitCount( CSMCascadeCount( splitCount, Config::Lighting::MAX_CSM_SPLITS_PER_LIGHT ) );

    EditorComponentField directionField = {};
    directionField._name = "Direction";
    directionField._dataGetter = [this](void* dataOut, [[maybe_unused]] void* user_data) noexcept { static_cast<float3*>(dataOut)->set(directionCache()); };
    directionField._dataSetter = [this](const void* data, [[maybe_unused]] void* user_data) { setDirection(*static_cast<const float3*>(data)); };
    directionField._type = EditorComponentFieldType::PUSH_TYPE;
    directionField._readOnly = lockDirection();
    directionField._basicType = PushConstantType::VEC3;

    editorComponent().registerField(MOV(directionField));

    for (U8 cascade = 0; cascade < Config::Lighting::MAX_CSM_SPLITS_PER_LIGHT; ++cascade) {
        EditorComponentField sceneFitField = {};
        Util::StringFormatTo( sceneFitField._name, "Fit CSM To AABB [ {} ]", cascade);
        sceneFitField._data = &_csmUseSceneAABBFit[cascade];
        sceneFitField._type = EditorComponentFieldType::PUSH_TYPE;
        sceneFitField._basicType = PushConstantType::BOOL;

        editorComponent().registerField(MOV(sceneFitField));
    }

    EditorComponentField csmNearClipField = {};
    csmNearClipField._name = "CSM Near Clip Offset";
    csmNearClipField._data = &_csmNearClipOffset;
    csmNearClipField._range = { -g_defaultLightDistance, g_defaultLightDistance };
    csmNearClipField._type = EditorComponentFieldType::PUSH_TYPE;
    csmNearClipField._readOnly = false;
    csmNearClipField._basicType = PushConstantType::FLOAT;

    editorComponent().registerField(MOV(csmNearClipField));

    RegisterVolumetricFields(editorComponent(), _volumetricScattering, _volumetricIntensity);

    EditorComponentField showConeField = {};
    showConeField._name = "Show direction cone";
    showConeField._data = &_showDirectionCone;
    showConeField._type = EditorComponentFieldType::PUSH_TYPE;
    showConeField._readOnly = false;
    showConeField._basicType = PushConstantType::BOOL;

    editorComponent().registerField(MOV(showConeField));

    EditorComponentField godRaysField = {};
    godRaysField._name = "Enable God Rays";
    godRaysField._data = &_enableGodRays;
    godRaysField._type = EditorComponentFieldType::PUSH_TYPE;
    godRaysField._readOnly = false;
    godRaysField._basicType = PushConstantType::BOOL;

    editorComponent().registerField(MOV(godRaysField));

    shadowSourceAngle(Angle::to_DEGREES(Angle::RADIANS_F{ SUN_ANGULAR_DIAMETER_RAD }));

    EditorComponentField sourceAngleField = {};
    sourceAngleField._name = "Source Angle";
    sourceAngleField._tooltip = "Angular diameter of the light in degrees. Larger values soften shadows faster away from their casters; 0 is hard.";
    sourceAngleField._data = &_shadowSourceAngle;
    sourceAngleField._range = { 0.f, Config::Lighting::MAX_SHADOW_SOURCE_ANGLE_DEGREES };
    sourceAngleField._type = EditorComponentFieldType::PUSH_TYPE;
    sourceAngleField._readOnly = false;
    sourceAngleField._basicType = PushConstantType::FLOAT;

    editorComponent().registerField(MOV(sourceAngleField));

    registerFields(editorComponent());

    Attorney::SceneNodeLightComponent::setBounds(sgn->getNode(), BoundingBox(float3(-g_defaultLightDistance * 0.5f), float3(-g_defaultLightDistance * 0.5f)));

    _positionCache.set(VECTOR3_ZERO);
    setCascadeCount(csmSplitCount());
}

void DirectionalLightComponent::setCascadeCount(const U8 cascadeCount)
{
    csmSplitCount(CSMCascadeCount(cascadeCount, Config::Lighting::MAX_CSM_SPLITS_PER_LIGHT));
    for (U8 cascade = 0u; cascade < Config::Lighting::MAX_CSM_SPLITS_PER_LIGHT; ++cascade)
    {
        for (EditorComponentField& field : editorComponent().fields())
        {
            if (field._data == &_csmUseSceneAABBFit[cascade])
            {
                field._readOnly = cascade >= csmSplitCount();
            }
        }
    }
    forgetCasterBounds(0u);
    for (auto& radii : _cascadeRadii)
    {
        radii.fill(0.f);
    }
    invalidateShadows();
}

void DirectionalLightComponent::forgetCasterBounds(const U8 firstView)
{
    for (size_t view = firstView; view < _cascadeBoundsFeedback.size(); ++view)
    {
        _cascadeBoundsFeedback[view].clear();
        _cascadeBoundsFeedback[view].resize(csmSplitCount());
    }
}

void DirectionalLightComponent::lockDirection(const bool state) noexcept {
    _lockDirection = state;

    TransformComponent* tComp = _parentSGN->get<TransformComponent>();
    if (tComp != nullptr) {
        tComp->editorLockRotation(lockDirection());
    }
}

void DirectionalLightComponent::OnData(const ECS::CustomEvent& data) {
    SGNComponent::OnData(data);

    if (data._type == ECS::CustomEvent::Type::TransformUpdated) {
        updateCache(data);
    } else if (data._type == ECS::CustomEvent::Type::EntityFlagChanged) {
        const SceneGraphNode::Flags flag = static_cast<SceneGraphNode::Flags>(data._flag);
        if (flag == SceneGraphNode::Flags::SELECTED) {
            const bool state = data._dataPair._first == 1u;
            drawImpostor(state);
        }
    }
}

float4 DirectionalLightComponent::ShadowSoftness(const Angle::DEGREES_F sourceAngle, const F32 coarsestCascadeTexelsPerMetre) noexcept
{
    const F32 degrees = sourceAngle;
    const F32 radians = Angle::to_RADIANS(Angle::DEGREES_F{ CLAMPED(degrees, 0.f, Config::Lighting::MAX_SHADOW_SOURCE_ANGLE_DEGREES) });
    const F32 widthPerMetre = 2.f * std::tan(0.5f * radians);
    if (widthPerMetre <= 0.f || coarsestCascadeTexelsPerMetre <= 0.f)
    {
        return { 0.f, Config::Lighting::SOFT_SHADOW_SEARCH_DISTANCE_M, 0.f, 0.f };
    }
    return { widthPerMetre, Config::Lighting::SOFT_SHADOW_SEARCH_DISTANCE_M, Config::Lighting::SOFT_SHADOW_MAX_FILTER_TEXELS / coarsestCascadeTexelsPerMetre, 0.f };
}

F32 DirectionalLightComponent::CascadeTexelsPerMetre(const mat4<F32>& lightVP, const U32 mapResolution) noexcept
{
    // GLSL reads the matrix column-major: its x row is elements 0, 4 and 8.
    const F32 uvPerMetre = std::sqrt(SQUARED(lightVP.mat[0]) + SQUARED(lightVP.mat[4]) + SQUARED(lightVP.mat[8]));
    return uvPerMetre * to_F32(mapResolution);
}

void DirectionalLightComponent::setDirection(const float3& direction) {
    TransformComponent* tComp = _parentSGN->get<TransformComponent>();
    if (tComp != nullptr) {
        tComp->setDirection(direction);
    }
}

} //namespace Divide
