/*
   Copyright (c) 2026 DIVIDE-Studio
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
#ifndef DVD_LIGHT_POOL_H_
#define DVD_LIGHT_POOL_H_

#include "Light.h"
#include "LightingFrame.h"
#include "LightUploadState.h"
#include "MovedShadowCasters.h"
#include "ShadowPassState.h"

#include "Core/Headers/PlatformContextComponent.h"
#include "Managers/Headers/FrameListenerManager.h"

namespace Divide {

namespace Attorney
{
    class LightPoolTestAccess;
}

namespace Time {
    class ProfileTimer;
};

class Frustum;
class ShaderProgram;

struct CameraSnapshot;

FWD_DECLARE_MANAGED_CLASS(ShaderBuffer);

class LightPool final : public FrameListener, public PlatformContextComponent
{
    friend class Attorney::LightPoolTestAccess;

  protected:
      struct LightProperties {
          /// rgb = diffuse
          /// w = cosOuterConeAngle;
          FColour4 _diffuse = { DefaultColours::WHITE.rgb, 0.0f };
          /// light position ((0,0,0) for directional lights)
          /// w = range
          float4 _position = { 0.0f, 0.0f, 0.0f, 0.0f };
          /// xyz = light direction (spot and directional lights only. (0,0,0) for point)
          /// w = cosInnerConeAngle
          float4 _direction = { 0.0f, 0.0f, 0.0f, 45.0f };
          /// x = light type: 0 - directional, 1 - point, 2 - spot, 3 - none
          /// y = shadow index (-1 = no shadows)
          /// z = spot cone slant height, stored as raw float bits (std::bit_cast). Read with intBitsToFloat in shaders.
          /// Rectangle uses diffuse.w and direction.w for half extents, direction.xyz for the normal,
          /// options.zw for the right axis (half2 xy, float z). Both axes are in view space.
          int4 _options = { 3, -1, 0, 0 };
      };

      struct PointShadowProperties
      {
          float4 _details;
          float4 _position;
      };
      struct SpotShadowProperties
      {
          float4 _details;
          float4 _position;
          mat4<F32> _vpMatrix;
          float4 _scattering; // xyz = radiance, w = squared bounding sphere radius
          float4 _direction; // xyz = world-space direction, w = inner cosine
          float4 _cone; // outer cosine, range, slant height, bounding sphere offset along direction
      };
      struct ShadowProperties {
          std::array<PointShadowProperties, Config::Lighting::MAX_SHADOW_CASTING_POINT_LIGHTS> _pointLights{};
          std::array<SpotShadowProperties, Config::Lighting::MAX_SHADOW_CASTING_SPOT_LIGHTS> _spotLights{};
          DirectionalShadowData _dirLights{};
          float4 _cameraViewDepthRow{};
          WorldAOLevelData _worldAO{};
          U32 _scatteringSpotMask = 0u;
          std::array<U32, 3> _padding{};

          /// Directional slots are cleared by ShadowMap::writeDirectionalShadows.
          void resetSpotScattering() noexcept
          {
              _scatteringSpotMask = 0u;
              for ( auto& light : _spotLights )
              {
                  light._scattering = VECTOR4_ZERO;
              }
          }

          [[nodiscard]] bufferPtr data() const noexcept { return (bufferPtr)_pointLights.data(); }
      };

  public:
    struct ShadowLightList
    {
        std::array<Light*, Config::Lighting::MAX_SHADOW_CASTING_LIGHTS> _entries{};
        U16 _count = 0u;
    };
    struct MovingVolume {
        BoundingSphere _volume;
        bool _staticSource = false;
        CasterSizeCull _sizeCull = CasterSizeCull::ALL_BANDS;
        U32 _layerMask = 0u; // Zero denotes an ordinary full-cache geometry change.
        LightType _lightType = LightType::COUNT;
        std::optional<BoundingSphere> _influenceBounds;

        [[nodiscard]] bool affectsLight(const LightType type, const BoundingSphere& lightBounds) const noexcept
        {
            return (_lightType == LightType::COUNT || _lightType == type) &&
                   ShadowVolumeAffectsLight(type == LightType::DIRECTIONAL, _volume, lightBounds) &&
                   (!_influenceBounds.has_value() || _influenceBounds->collision(lightBounds));
        }
    };
    using LightList = fixed_vector<Light*, 32u, true>;

    static void InitStaticData( PlatformContext& context );
    static void DestroyStaticData();

    explicit LightPool(PlatformContext& context);
    ~LightPool() override;

    [[nodiscard]] LightContribution contribution(const Light& light) const noexcept
    {
        return _lightingFrame.resolve(light.getGUID(), light.intensity());
    }

    /// The one directional light whose contact shadows are traced in screen space: the first that lights the scene and casts
    /// shadows. Returns false if there is none, for example at night.
    [[nodiscard]] bool screenSpaceShadowDirection(float3& directionToLightOut) const;

    /// False for a light that is off, on its own or with all lights of its type
    [[nodiscard]] bool isLit( const Light& light ) const noexcept;

    [[nodiscard]] bool addLight(Light& light);
    [[nodiscard]] bool removeLight(const Light& light);
    void toggleLightType(const LightType type)                   noexcept { toggleLightType(type, !lightTypeEnabled(type)); }
    void toggleLightType(const LightType type, const bool state) noexcept { _lightTypeState[to_U32(type)] = state; }

    [[nodiscard]] bool lightTypeEnabled(const LightType type) const noexcept { return _lightTypeState[to_U32(type)]; }
    [[nodiscard]] U32 getActiveLightCount(const RenderStage stage, const LightType type) const noexcept { return _activeLightCount[to_base(stage)][to_U32(type)]; }

    bool clear() noexcept;
    /// Calls func(Light*) for every light of the given type while holding the pool's shared lock.
    /// func must not call back into LightPool members that take the light lock (e.g. debugLight).
    template<typename Func>
    void forEachLight(const LightType type, Func&& func) const
    {
        SharedLock<SharedMutex> r_lock(_lightLock);
        for (Light* light : _lights[to_U32(type)])
        {
            func(light);
        }
    }

    void sortLightData(RenderStage stage, const CameraSnapshot& cameraSnapshot);
    [[nodiscard]] LightDataBinding uploadLightData(RenderStage stage, const CameraSnapshot& cameraSnapshot, GFX::MemoryBarrierCommand& memCmdInOut);
    /// Main thread, after every stage finished recording: writes this frame's shadow slot indices into the
    /// light lists uploaded by uploadLightData (stages record in parallel with the shadow pass that assigns them).
    void patchShadowIndices(GFX::MemoryBarrierCommand& memCmdInOut);

    void drawLightImpostors(GFX::CommandBuffer& bufferInOut) const;

    void preRenderAllPasses(const Camera* playerCamera, const LightingFrame& lightingFrame);
    /// Fits the directional shadow slots to the shadow-casting directional lights and local players (decision 0053).
    /// Players past viewCount give up their shadows until they have a view again.
    /// Main thread, before the first player's pass of a frame records anything.
    void updateCSMLayout(U8 localPlayerCount, U8 viewCount);
    /// Lets the lights of the next scene use the shadow layers of this one.
    void releaseShadowMaps();

    void onVolumeMoved(const BoundingSphere& volume, bool staticSource, CasterSizeCull sizeCull);
    /// Takes the lock once for the whole list, so prefer this when many casters move
    void onVolumesMoved( std::span<const MovedShadowCaster> casters );
    /// Start of every simulation tick, before nodes report this tick's movement.
    void onSimulationTick();
    void invalidateShadowLayers(const BoundingSphere& volume, U32 layerMask, LightType lightType,
                                const std::optional<BoundingSphere>& influenceBounds = std::nullopt);
    void onVolumeChanged(const BoundingSphere& previous, bool previousStatic,
                         const BoundingSphere& current, bool currentStatic, CasterSizeCull sizeCull);

    /// nullptr = disabled
    void debugLight(Light* light);
    [[nodiscard]] Light* debugLight() const noexcept;

    PROPERTY_RW(bool, lightImpostorsEnabled, false);

  protected:
    [[nodiscard]] bool frameStarted(const FrameEvent& evt) override;
    [[nodiscard]] bool frameEnded(const FrameEvent& evt) override;

  protected:
    using LightShadowProperties = std::array<Light::ShadowProperties, Config::Lighting::MAX_SHADOW_CASTING_LIGHTS>;

    friend class RenderPass;
    void generateShadowMaps(PlayerIndex playerPass, const Camera& playerCamera, GFX::CommandBuffer& bufferInOut, GFX::MemoryBarrierCommand& memCmdInOut);

    [[nodiscard]] LightList::const_iterator findLightLocked(const I64 GUID, const LightType type) const {
        return eastl::find_if(cbegin(_lights[to_U32(type)]), cend(_lights[to_U32(type)]),
                              [GUID](Light* const light) noexcept {
                                  return light && light->getGUID() == GUID;
                              });
    }

    [[nodiscard]] bool isShadowCacheInvalidated(Light* light, size_t movedVolumeCount);


    [[nodiscard]] static bool IsLightInViewFrustum(const Frustum& frustum, const Light* light) noexcept;


    friend class ShadowMap;
    static ShaderBuffer* ShadowBuffer() { return s_shadowBuffer.get(); }

  public:
    /// Main thread only. PostFX records after preRenderAllPasses and before shadow slots are assigned.
    [[nodiscard]] static bool HasVolumetricScatterCandidate() noexcept { return s_hasVolumetricScatterCandidate; }

  private:
      void setDebugLightLocked(Light* light);

  private:
     struct SceneData {
         // x = directional light count, y = point light count, z = spot light count, w = reserved
         uint4 _globalData = { 0, 0, 0, 0 };
         // a = reserved
         FColour4 _ambientColour = DefaultColours::BLACK;
         mat4<F32> _padding0[3]; float4 _padding1[2];
     };

    using LightCountPerType = std::array<U32, to_base(LightType::COUNT)>;

    struct ViewLightData
    {
        ViewLightData();
        ~ViewLightData();
        ViewLightData(ViewLightData&&) noexcept;
        ViewLightData& operator=(ViewLightData&&) noexcept;
        ViewLightData(const ViewLightData&) = delete;
        ViewLightData& operator=(const ViewLightData&) = delete;

        vector<LightProperties> _properties;
        vector<Light*> _lights;
        SceneData _scene;
        ShaderBuffer_uptr _lightBuffer;
        ShaderBuffer_uptr _sceneBuffer;
    };
    using ViewLightDataList = vector<ViewLightData>;

    [[nodiscard]] static ViewLightData& AcquireViewLightData(ViewLightDataList& views, size_t& usedCount);
    [[nodiscard]] static U32 LightBufferCapacity(size_t lightCount) noexcept;
    [[nodiscard]] const Light* screenSpaceShadowLight() const;
    U32 uploadLightList(RenderStage stage, const LightList& lights, const mat4<F32>& viewMatrix, ViewLightData& view);

    std::array<LightCountPerType, to_base(RenderStage::COUNT)> _activeLightCount{};
    std::array<LightList,         to_base(RenderStage::COUNT)> _sortedLights{};
    std::array<LightList,         to_base(RenderStage::COUNT)> _sortScratch{};
    std::array<ViewLightDataList, to_base(RenderStage::COUNT)> _viewLightData{};
    std::array<size_t,            to_base(RenderStage::COUNT)> _usedViewLightData{};

    std::array<LightList,         to_base(LightType::COUNT)>   _lights{};
    std::array<bool,              to_base(LightType::COUNT)>   _lightTypeState{};
    ShadowProperties _shadowBufferData;
    std::array<ShadowCameraState<mat4<F32>>, Config::MAX_LOCAL_PLAYER_COUNT> _directionalShadowCameras;
    LightingFrame _lightingFrame{};
    std::array<F32, Config::MAX_LOCAL_PLAYER_COUNT> _shadowTessPixelScales{};
    std::array<F32, 3> _shadowRangeCameraEye{};
    std::array<F32, 2> _shadowVisibilityDistances{};
    U32 _shadowRenderMask = 0u;
    std::array<U8, 3> _shadowSampleCounts{};

    mutable SharedMutex _movedSceneVolumesLock;
    vector<MovingVolume> _movedSceneVolumes;
    ShadowMovementBatch _shadowMovementBatch;
    InterpolatingShadowCasters<fixed_vector<MovingVolume, Config::Lighting::INTERPOLATING_SHADOW_CASTERS_INLINE, true>> _interpolatingCasters;

    mutable SharedMutex _lightLock{};
    vector<Light*> _boundsUpdateLights;
    Light* _debugLight = nullptr;
    Time::ProfileTimer& _shadowPassTimer;
    U32                 _totalLightCount = 0u;
    bool                _shadowBufferDirty = false;

    static Handle<Texture>       s_lightIconsTexture;
    static Handle<ShaderProgram> s_lightImpostorShader;
    static ShaderBuffer_uptr s_shadowBuffer;
    static bool s_hasVolumetricScatterCandidate;
};

FWD_DECLARE_MANAGED_CLASS(LightPool);

};  // namespace Divide

#endif //DVD_LIGHT_POOL_H_
