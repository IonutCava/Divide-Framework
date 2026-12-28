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
#ifndef DVD_LIGHT_COMPONENT_H_
#define DVD_LIGHT_COMPONENT_H_

#include "Graphs/Headers/SceneGraphNode.h"
#include "ShadowPassState.h"
#include "Rendering/Lighting/ShadowMapping/Headers/ShadowMap.h"
#include "Core/Math/BoundingVolumes/Headers/BoundingSphere.h"

#include <ECS/Event/IEventListener.h>

namespace Divide {

namespace TypeUtil {
    [[nodiscard]] const char* LightTypeToString(LightType lightType) noexcept;
    [[nodiscard]] LightType StringToLightType(const string& name);
};

struct TransformUpdated;

class Camera;
class LightPool;
class SceneGraphNode;
class EditorComponent;
class SceneRenderState;
/// A light object placed in the scene at a certain position
class Light : public GUIDWrapper, public ECS::Event::IEventListener
{
public:

    // Worst case scenario: cube shadows = 6 passes
    struct ShadowProperties
    {
        // x = light type, y = arrayOffset, z - bias, w - strength
        float4 _lightDetails{0.f, -1.f, 0.f, 1.f};
        /// light's position in world space. w - csm split distances (or whatever else might be needed)
        std::array<float4, 6> _lightPosition{};
        std::array<mat4<F32>, 6> _lightVP{};
        bool _dirty = false;
    };

    /// Shadow state of one local player's view of the light. Directional lights keep one per local player, since each
    /// player's cascades follow its own camera (decision 0053). Other light types keep only view 0.
    struct ShadowView
    {
        ShadowProperties _properties;
        U32 _layersDirty = 0u;
        U32 _pendingCascades = 0u;
        U32 _dynamicLayersDirty = 0u;
        U32 _dynamicLayers = 0u;
        bool _staticDirty = true;
        bool _dynamicDirty = true;
        bool _viewDirty = false;
    };

    explicit Light(SceneGraphNode* sgn, F32 range, LightType type, LightPool& parentPool);
    virtual ~Light() override;

    [[nodiscard]] FColour3 getDiffuseColour()                    const noexcept;
                    void   getDiffuseColour(FColour3& colourOut) const noexcept;

    void setDiffuseColour(const UColour3& newDiffuseColour) noexcept;
    void setDiffuseColour(const FColour3& newDiffuseColour) noexcept;

    void toggleEnabled() noexcept;

    [[nodiscard]] const LightType& getLightType() const noexcept;

    [[nodiscard]] F32 distanceSquared(const float3& pos) const noexcept;

    [[nodiscard]] const ShadowProperties& getShadowProperties() const noexcept;

    [[nodiscard]] const mat4<F32>& getShadowVPMatrix(const U8 index) const noexcept;
                  void             setShadowVPMatrix(const U8 index, const mat4<F32>& newValue) noexcept;

    [[nodiscard]] F32 getShadowFloatValues(const U8 index) const noexcept;
    void setShadowFloatValue(const U8 index, const F32 newValue) noexcept;

    [[nodiscard]] const float4& getShadowLightPos(const U8 index) const noexcept;
                  void             setShadowLightPos(const U8 index, const float3& newValue) noexcept;

    U16  getShadowArrayOffset() const noexcept;
    void setShadowArrayOffset(const U16 offset) noexcept;

    void cleanShadowProperties() noexcept;

    /// Selects the view the shadow accessors below read and write. Directional lights take the local player index.
    void shadowView( U8 view ) noexcept;
    [[nodiscard]] U8 shadowView() const noexcept;
    [[nodiscard]] U8 shadowViewCount() const noexcept;
    /// Marks the static and dynamic shadows of every view dirty, for changes that do not depend on the player.
    void invalidateShadows() noexcept;
    /// Forgets the shadow layers of `firstView` and every later one, after they were released or the shadow maps were recreated.
    void clearShadowArrayOffsets( U8 firstView = 0u ) noexcept;
    /// True while `firstView` or a later one holds shadow layers.
    [[nodiscard]] bool hasShadowArrayOffset( U8 firstView = 0u ) const noexcept;


public:
    PROPERTY_R_IW(BoundingSphere, boundingVolume);
    PROPERTY_R(float3, positionCache);
    PROPERTY_R(float3, directionCache);
    PROPERTY_RW(bool, castsShadows);
    PROPERTY_RW(bool, enabled);
    /// Light range used for attenuation computation. Range = radius (not diameter!)
  protected:
    F32 _range = 10.f;
  public:
    void range(F32 value) noexcept;
    [[nodiscard]] F32 range() const noexcept { return _range; }
    /// Light intensity in "lumens" (not really). Just a colour multiplier for now. ToDo: fix that -Ionut
    PROPERTY_RW(F32, intensity, 1.f);
    PROPERTY_RW(F32, shadowSourceRadius, 0.f);
    /// Index used to look up shadow properties in shaders
    PROPERTY_R_IW(I32, shadowPropertyIndex, -1);
    PROPERTY_RW(U32, tag, 0u);

    // The shadow refresh state below belongs to the selected shadow view.
    [[nodiscard]] bool staticShadowsDirty() const noexcept;
    void staticShadowsDirty( bool state ) noexcept;
    [[nodiscard]] bool dynamicShadowsDirty() const noexcept;
    void dynamicShadowsDirty( bool state ) noexcept;
    [[nodiscard]] U32 shadowLayersDirty() const noexcept;
    void shadowLayersDirty( U32 mask ) noexcept;
    /// Cascades with a caster still waiting for its shader. Only these are requested again.
    [[nodiscard]] U32 pendingShadowCascades() const noexcept;
    void pendingShadowCascades( U32 mask ) noexcept;
    /// Layers whose dynamic casters changed. The static base of these layers is still good.
    [[nodiscard]] U32 dynamicShadowLayersDirty() const noexcept;
    void dynamicShadowLayersDirty( U32 mask ) noexcept;
    /// Layers whose last refresh drew dynamic casters. A caster that moves away leaves its old shadow in these.
    [[nodiscard]] U32 dynamicShadowLayers() const noexcept;
    void dynamicShadowLayers( U32 mask ) noexcept;
    /// The player view moved. Only the layers drawn from a view that follows it need a refresh.
    [[nodiscard]] bool shadowViewDirty() const noexcept;
    void shadowViewDirty( bool state ) noexcept;

    /// Same as showDirectionCone but triggered differently (i.e. on selection in editor)
    PROPERTY_R_IW(bool, drawImpostor, false);
    PROPERTY_R_IW(SceneGraphNode*, sgn, nullptr);

   protected:
     friend class LightPool;
     void updateCache(const ECS::CustomEvent& event);
     void registerFields(EditorComponent& comp);
     static void RegisterVolumetricFields(EditorComponent& comp, bool& enabled, F32& intensity);
     virtual void updateBoundingVolume(const Camera* playerCamera);

   protected:
    [[nodiscard]] ShadowView& activeShadowView() noexcept;
    [[nodiscard]] const ShadowView& activeShadowView() const noexcept;

   protected:
    LightPool& _parentPool;
    vector<ShadowView> _shadowViews;
    /// Shared by every view: x = light type, z = bias, w = strength. y, the layer offset, is per view.
    float4 _shadowDetails{0.f, -1.f, 0.f, 1.f};
    ShadowRangeState _shadowRangeState;
    UColour4  _colour;
    LightType _type{LightType::COUNT};
    U8 _shadowView = 0u;
};

};  // namespace Divide

#endif //DVD_LIGHT_COMPONENT_H_

#include "Light.inl"
