/*
   Copyright (c) 2018-2026 DIVIDE-Studio
   Copyright (c) 2009-2026 Ionut Cava

   This file is part of DIVIDE Framework.

   Permission is hereby granted, free of charge, to any person obtaining a copy
   of this software
   and associated documentation files (the "Software"), to deal in the Software
   without restriction,
   including without limitation the rights to use, copy, modify, merge, publish,
   distribute, sublicense,
   and/or sell copies of the Software, and to permit persons to whom the
   Software is furnished to do so,
   subject to the following conditions:

   The above copyright notice and this permission notice shall be included in
   all copies or substantial portions of the Software.

   THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
   IMPLIED,
   INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY, FITNESS FOR A
   PARTICULAR PURPOSE AND NONINFRINGEMENT.
   IN NO EVENT SHALL THE AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM,
   DAMAGES OR OTHER LIABILITY,
   WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM, OUT OF OR
   IN CONNECTION WITH THE SOFTWARE
   OR THE USE OR OTHER DEALINGS IN THE SOFTWARE.

 */

#pragma once
#ifndef DVD_DIRECTIONAL_LIGHT_COMPONENT_H_
#define DVD_DIRECTIONAL_LIGHT_COMPONENT_H_

#include "Rendering/Lighting/Headers/CascadeGridAnchor.h"
#include "Rendering/Lighting/Headers/Light.h"
#include "Rendering/Lighting/Headers/ShadowCasterBounds.h"

namespace Divide {

BEGIN_COMPONENT_EXT1(DirectionalLight, ComponentType::DIRECTIONAL_LIGHT, Light)
   public:
    using PerSplitToggle = std::array<bool, Config::Lighting::MAX_CSM_SPLITS_PER_LIGHT>;

   public:

    explicit DirectionalLightComponent(SceneGraphNode* sgn, PlatformContext& context);

    void setDirection(const float3& direction);

    /// Caster bounds and cascade radii of the selected shadow view: each local player's cascades follow its own camera.
    [[nodiscard]] vector<ShadowCasterBounds>& cascadeBoundsFeedback() noexcept { return _cascadeBoundsFeedback[shadowView()]; }
    [[nodiscard]] const vector<ShadowCasterBounds>& cascadeBoundsFeedback() const noexcept { return _cascadeBoundsFeedback[shadowView()]; }
    [[nodiscard]] F32& cascadeRadius(const U8 split) noexcept { return _cascadeRadii[shadowView()][split]; }
    /// Follows a change of the configured cascade count. The caller recreates the shadow layers.
    void setCascadeCount(U8 cascadeCount);
    void forgetCasterBounds(U8 firstView);
    [[nodiscard]] CascadeGridAnchor& cascadeGrid(const PlayerIndex player, const U8 split) noexcept { return _cascadeGrids.at(player, split); }

    PROPERTY_RW(U8, csmSplitCount, 3u);
    /// CSM extra back up distance for light position
    PROPERTY_RW(F32, csmNearClipOffset, 0.0f);
    /// If this is true, we use the combined AABB of culled shadow casters to "correct" each split frustum to avoid near-clipping/culling artefacts.
    PROPERTY_RW(PerSplitToggle, csmUseSceneAABBFit, create_array<Config::Lighting::MAX_CSM_SPLITS_PER_LIGHT>(true));
    /// Multiplier for this light's shadowed in-scattering (volumetric shafts). Only shadow-casting lights scatter.
    PROPERTY_RW(F32, volumetricIntensity, 1.f);
    /// Does this light contribute shadowed in-scattering (volumetric shafts)?
    PROPERTY_RW(bool, volumetricScattering, true);
    /// If this is true, we render a cone narrow cone to approximate the light's direction
    PROPERTY_RW(bool, showDirectionCone, false);
    /// Screen-space god rays / crepuscular shafts for this directional light
    PROPERTY_RW(bool, enableGodRays, true);
    /// Angular diameter of the light source in degrees. Sets how fast shadows soften away from their casters; 0 is hard.
    /// The constructor sets it to the sun's diameter (SUN_ANGULAR_DIAMETER_RAD).
    PROPERTY_RW(F32, shadowSourceAngle, 0.f);
    /// If true, the direction of this light component can't be modified in the editor (e.g. the light attached to the sun depends on the sun position!)
    PROPERTY_R(bool, lockDirection, false);

    void lockDirection(const bool state) noexcept;

    /// CSMShadowProperties::_softness. x = penumbra width per metre of occluder distance, y = blocker search distance in metres,
    /// z = widest penumbra in metres (SOFT_SHADOW_MAX_FILTER_TEXELS of the coarsest cascade); x and z are 0 when the source angle is 0.
    [[nodiscard]] static float4 ShadowSoftness(Angle::DEGREES_F sourceAngle, F32 coarsestCascadeTexelsPerMetre) noexcept;
    /// Shadow-map texels per world metre of a biased cascade view-projection, along the map's x axis.
    [[nodiscard]] static F32 CascadeTexelsPerMetre(const mat4<F32>& lightVP, U32 mapResolution) noexcept;

protected:
     void OnData(const ECS::CustomEvent& data) override;

protected:
    friend class LightPool;
    ShadowDirectionalSettingsState<Config::Lighting::MAX_CSM_SPLITS_PER_LIGHT> _shadowDirectionalSettings;
    std::array<vector<ShadowCasterBounds>, Config::MAX_LOCAL_PLAYER_COUNT> _cascadeBoundsFeedback;
    CascadeGridAnchors _cascadeGrids;
    std::array<std::array<F32, Config::Lighting::MAX_CSM_SPLITS_PER_LIGHT>, Config::MAX_LOCAL_PLAYER_COUNT> _cascadeRadii{};
END_COMPONENT(DirectionalLight);

}  // namespace Divide

#endif //DVD_DIRECTIONAL_LIGHT_COMPONENT_H_
