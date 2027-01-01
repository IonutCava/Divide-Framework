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
#ifndef DVD_SHADOW_MAP_H_
#define DVD_SHADOW_MAP_H_

#include "Platform/Video/Buffers/RenderTarget/Headers/RenderTarget.h"
#include "Platform/Video/Headers/RenderStagePass.h"
#include "Platform/Video/Headers/DepthConvention.h"
#include "Rendering/Lighting/Headers/ShadowPassState.h"

namespace Divide {

enum class ShadowType : U8 {
    SINGLE = 0,
    CSM,
    CUBEMAP,
    COUNT
};

namespace Names {
    static const char* shadowType[] = {
          "SINGLE", "CSM", "CUBEMAP", "UNKNOWN"
    };
}

class Light;
class DirectionalLightComponent;
enum class CasterSizeCull : U8;
class BoundingBox;
class BoundingSphere;
class Camera;
struct CameraSnapshot;
struct CascadeGridAnchor;
struct PushConstantsStruct;
class Pipeline;
class ShaderProgram;
class ShadowMapInfo;
class SceneRenderState;
struct WorldAOCacheKey;
struct WorldAOLevelData;
class WorldAOGenerator;
struct ShadowRefreshFeedback;
struct ShadowRefreshPlan;
struct ShadowStaticCacheKey;

enum class LightType : U8;

namespace GFX {
    class CommandBuffer;
    struct MemoryBarrierCommand;
}

class LightPool;
class SceneState;
struct Configuration;
class PlatformContext;

struct DirectionalShadowSource
{
    const DirectionalLightComponent* _light = nullptr;
    F32 _intensity = 0.f;
    bool _shadedByClouds = false;
};

/// GPU layout shared with shadowUtils.frag.
struct CSMShadowProperties
{
    float4 _details;
    /// Penumbra width per metre, blocker search distance in metres, penumbra cap in metres, 1 when the blur wrote the caster depths.
    float4 _softness;
    /// RGB in-scattered radiance, w = 1 when the slot contributes.
    float4 _scattering;
    /// World-space light travel direction, w = 1 when the clouds shade the light.
    float4 _direction;
    std::array<float4, Config::Lighting::MAX_CSM_SPLITS_PER_LIGHT> _position{};
    std::array<mat4<F32>, Config::Lighting::MAX_CSM_SPLITS_PER_LIGHT> _vpMatrix{};
};

using DirectionalShadowSources = std::array<DirectionalShadowSource, Config::Lighting::MAX_SHADOW_CASTING_DIRECTIONAL_LIGHTS>;
using DirectionalShadowData = std::array<CSMShadowProperties, Config::Lighting::MAX_SHADOW_CASTING_DIRECTIONAL_LIGHTS>;

class ShadowMapGenerator {

public:
    virtual ~ShadowMapGenerator() = default;

protected:
    explicit ShadowMapGenerator(GFXDevice& context, ShadowType type) noexcept;

    friend class ShadowMap;
    /// Returns the layers it redrew: the plan's update mask plus any of its view layers whose view changed.
    [[nodiscard]] virtual U32 render( const Camera& playerCamera,
                                      Light& light,
                                      U16 lightIndex,
                                      ShadowRefreshFeedback& feedbackOut,
                                      GFX::CommandBuffer& bufferInOut,
                                      GFX::MemoryBarrierCommand& memCmdInOut,
                                      const ShadowRefreshPlan& refreshPlan ) = 0;

    virtual void updateMSAASampleCount([[maybe_unused]] const U8 sampleCount) { }
    virtual void finishRender() { }

    /// invocationCount is the most layers a single draw can blur.
    [[nodiscard]] Pipeline* createBlurPipeline( U32 invocationCount, std::span<const char* const> fragmentDefines, Handle<ShaderProgram>& shaderOut ) const;
    /// Single layer target that matches the shadow map and that every caster is drawn into.
    [[nodiscard]] RenderTargetHandle allocateDrawBuffer( const char* name, U8 msaaSamples ) const;
    [[nodiscard]] static SamplerDescriptor BlurSampler() noexcept;
    static void SetBlurOffsets( U16 resolution, PushConstantsStruct& constantsOut ) noexcept;
    /// Blurs the shadow map layers horizontally into blurBuffer and vertically back. The shader reads colourSlots from TEX_0 on, in order.
    void blurLayers( const RenderTargetHandle& blurBuffer,
                     std::span<const RTColourAttachmentSlot> colourSlots,
                     Pipeline* pipeline,
                     PushConstantsStruct constants,
                     U16 layerOffset,
                     U16 layerCount,
                     GFX::CommandBuffer& bufferInOut ) const;

protected:
    GFXDevice& _context;
    const ShadowType _type;
};

FWD_DECLARE_MANAGED_STRUCT(DebugView);
/// All the information needed for a single light's shadowmap
NOINITVTABLE_CLASS(ShadowMap)
{
  public:
    static constexpr U8 MAX_SHADOW_FRAME_LIFETIME = 32u;
    /// Most CSM layers the slot layout can reach (decision 0053): every directional light seen by every local player.
    static constexpr U16 CSM_LAYER_COUNT = ComputeCSMSlotLayout( Config::Lighting::MAX_SHADOW_CASTING_DIRECTIONAL_LIGHTS,
                                                                 Config::MAX_LOCAL_PLAYER_COUNT,
                                                                 Config::Lighting::MAX_CSM_SPLITS_PER_LIGHT,
                                                                 Config::Lighting::MIN_CSM_SLOT_RESOLUTION,
                                                                 Config::Lighting::MIN_CSM_SLOTS,
                                                                 Config::Lighting::MIN_CSM_SLOT_RESOLUTION ).layerCount();
    /// Stage pass index of the world AO pass. It follows the cascade passes, which are numbered per light within a
    /// player's pass; its depth maps live in their own target.
    static constexpr U8 WORLD_AO_PASS_INDEX = Config::Lighting::MAX_SHADOW_CASTING_DIRECTIONAL_LIGHTS * Config::Lighting::MAX_CSM_SPLITS_PER_LIGHT;
    /// World AO draws depth only, so it takes the variant after the light types: materials keep one shader
    /// and one render state per variant, and every light type writes moments.
    static constexpr RenderStagePass::VariantType WORLD_AO_VARIANT = static_cast<RenderStagePass::VariantType>( ShadowType::COUNT );
    static_assert( to_base( ShadowType::COUNT ) < to_base( RenderStagePass::VariantType::COUNT ), "World AO needs a stage pass variant of its own" );
    /// Per-frame descriptor set slot of the world AO depth maps.
    static constexpr U8 WORLD_AO_BIND_SLOT = 3u;

    /// Unfiltered caster depth beside the CSM moments (decision 0032).
    static constexpr RTColourAttachmentSlot CSM_CASTER_DEPTH_SLOT = RTColourAttachmentSlot::SLOT_1;

    [[nodiscard]] static TextureDescriptor CasterDepthDescriptor( U16 layerCount ) noexcept;
    [[nodiscard]] static SamplerDescriptor CasterDepthSampler() noexcept;

    /// The current split of the CSM targets into slots. It changes only through updateCSMLayout.
    [[nodiscard]] static const CSMSlotLayout& CSMLayout() noexcept
    {
        return s_csmLayout;
    }

    /// Shadow map layers reserved per directional light and player: the configured cascade count.
    [[nodiscard]] static U8 CSMCascadesPerLight() noexcept
    {
        return s_csmLayout._cascadesPerSlot;
    }

    /// The layout the current settings, shadow-casting directional lights and local players need.
    [[nodiscard]] static CSMSlotLayout RequiredCSMLayout( const Configuration& config, U32 directionalLights, U8 localPlayers ) noexcept;
    /// Recreates the CSM targets for a new layout and drops every directional layer reservation and cached base.
    /// Main thread only, outside a shadow pass. Returns false when the layout is unchanged.
    static bool updateCSMLayout( GFXDevice& context, const CSMSlotLayout& layout );
    /// Owner of a light's layers in the shadow maps: per local player for a directional light (decision 0053).
    [[nodiscard]] static I64 LayerOwner( const Light& light ) noexcept;

    [[nodiscard]] static constexpr RTBlitEntry ScratchBlit( const U16 destinationLayer ) noexcept
    {
        return
        {
            ._input = { ._layerOffset = 0u, ._index = 0u },
            ._output = { ._layerOffset = destinationLayer, ._index = 0u }
        };
    }

    [[nodiscard]] static mat4<F32> BiasedViewProjection( const mat4<F32>& viewProjection, const bool reverseDepth = Config::Depth::REVERSE_Z ) noexcept
    {
        if ( reverseDepth )
        {
            static const mat4<F32> REVERSE_DEPTH_BIAS{
                0.5f, 0.f, 0.f, 0.f,
                0.f, 0.5f, 0.f, 0.f,
                0.f, 0.f, -1.f, 0.f,
                0.5f, 0.5f, 1.f, 1.f
            };
            return mat4<F32>::Multiply( REVERSE_DEPTH_BIAS, viewProjection );
        }
        return mat4<F32>::Multiply( MAT4_BIAS_ZERO_ONE_Z, viewProjection );
    }

    // Snaps a cascade centre to a light-space grid so the cascade view-projection only changes when the camera crosses
    // a cell. The result stays within step / 2 of the input along each light-space axis. The grid passes through anchor.
    [[nodiscard]] static float3 SnapCascadeCenter( const float3& center, const float3& lightDirection, F32 step,
                                                   const float3& anchor = VECTOR3_ZERO ) noexcept;

    // Bounding sphere of the camera frustum slice between two fractions of its near-to-far range: xyz is the world-space
    // centre, w the radius rounded up to 1/16 m. The radius depends on the projection alone, so it is identical for every view.
    [[nodiscard]] static float4 CascadeSliceSphere( const CameraSnapshot& camera, F32 nearFraction, F32 farFraction,
                                                    bool reverseDepth = Config::Depth::REVERSE_Z ) noexcept;

    // Keep coverageRadius per light and split. Start at zero for a tight first fit. The near plane reaches at least
    // minLightReach from the centre towards the light, extended in whole snap steps. Keep grid per light, view and split;
    // without it the texel grid turns about the world origin.
    [[nodiscard]] static float3 FitCascadeCamera( Camera& camera, const float4& sliceSphere, const float3& lightDirection,
                                                 F32 nearOffset, U32 resolution, const BoundingBox* casters, F32& coverageRadius,
                                                 F32 minLightReach = 0.f, CascadeGridAnchor* grid = nullptr );

    // The entry of Config::Lighting::CSM_CASTER_SIZE_BANDS that applies to a cascade. splitEnds holds each cascade's
    // far distance from the camera in metres; a cascade starts where the previous one ends.
    [[nodiscard]] static const Config::Lighting::CSMCasterSizeBand& CascadeCasterSizeBand( std::span<const F32> splitEnds,
                                                                                           U8 cascade ) noexcept;
    // Smallest caster extent drawn into a cascade
    [[nodiscard]] static F32 CascadeMinCasterExtent( std::span<const F32> splitEnds,
                                                     U8 cascade,
                                                     CasterSizeCull sizeCull ) noexcept;
    // Mask of the cascades that draw a caster. shadowMatrices holds one BiasedViewProjection per cascade.
    [[nodiscard]] static U32 CascadesReachedBy( std::span<const mat4<F32>> shadowMatrices,
                                                std::span<const F32> splitEnds,
                                                const BoundingSphere& caster,
                                                CasterSizeCull sizeCull ) noexcept;

    // Extra distance, rounded up to a whole step, that a cascade's near plane must move towards the light beyond
    // halfDepth from its centre so the given casters are not clipped. Zero when they already fit.
    [[nodiscard]] static F32 CascadeCasterDepthExtension( const BoundingBox& casters, const float3& center, const float3& lightDirection,
                                                          F32 halfDepth, F32 step ) noexcept;

    [[nodiscard]] static ShadowStaticCacheKey StaticCacheKey(const Configuration& config, const Light& light, const Camera& shadowCamera,
                                                             const Camera& playerCamera, const RenderTarget& target,
                                                             U8 splitCount);
    static void restoreStaticBase(RenderTargetID source, RenderTargetID destination, U16 sourceLayer,
                                  GFX::CommandBuffer& bufferInOut);

  public:
    // Init and destroy buffers, shaders, etc
    static void initShadowMaps(GFXDevice& context);
    static void destroyShadowMaps(GFXDevice& context);

    static void reset();

    // Reset usage flags and set render targets back to default settings
    static void resetShadowMaps();

    static void bindShadowMaps(PlayerIndex playerPass, GFX::CommandBuffer& bufferInOut);
    static U32  getLightLayerRequirements(const Light& light);
    /// Releases the layers that the light holds for `firstView` and every later one
    static void freeShadowMapOffset(const Light& light, U8 firstView = 0u);
    static bool tryReuseShadowMaps(const Light& light);
    static bool markShadowMapsUsed(Light& light);
    /// refreshedLayersOut receives the layers that were redrawn, which can be none when only the view was in question.
    static bool generateShadowMaps( const Camera& playerCamera,
                                    Light& light,
                                    ShadowRefreshFeedback& feedbackOut,
                                    GFX::CommandBuffer& bufferInOut,
                                    GFX::MemoryBarrierCommand& memCmdInOut,
                                    const ShadowRefreshPlan& refreshPlan,
                                    U32& refreshedLayersOut );
    static void finishShadowMaps();
    /// Returns the number of slots that contribute volumetric scattering.
    [[nodiscard]] static U32 writeDirectionalShadows(const Configuration& config, const DirectionalShadowSources& sources, DirectionalShadowData& dataOut) noexcept;

    static ShadowType getShadowTypeForLightType(LightType type) noexcept;
    static LightType getLightTypeForShadowType(ShadowType type) noexcept;

    static const RenderTargetHandle& getShadowMap(LightType type);
    static const RenderTargetHandle& getShadowMapCache(LightType type);

    static const RenderTargetHandle& getShadowMap(ShadowType type);
    static const RenderTargetHandle& getShadowMapCache(ShadowType type);

    [[nodiscard]] static bool prepareDebugViewShader(LightType type);
    static void setDebugViewLight(GFXDevice& context, Light* light);
    static void clearDebugViewLight(GFXDevice& context, const Light* light);

    static void setMSAASampleCount(ShadowType type, U8 sampleCount);

    static vector<Camera*>& shadowCameras(const ShadowType type) noexcept { return s_shadowCameras[to_base(type)]; }

    // Query variant-wide exclusions before the prepass knows which lights affect a pixel.
    [[nodiscard]] static constexpr RenderStagePass LocalCasterPass(const ShadowType type) noexcept
    {
        return {RenderStage::SHADOW, RenderPassType::MAIN_PASS, g_AllIndicesID,
                static_cast<RenderStagePass::VariantType>(type), RenderStagePass::PassIndex::COUNT};
    }

    [[nodiscard]] static constexpr RenderStagePass WorldAOStagePass() noexcept
    {
        return {RenderStage::SHADOW, RenderPassType::COUNT, WORLD_AO_PASS_INDEX, WORLD_AO_VARIANT};
    }

    /// Directional cascade (not World AO) whose index is at most maxCascade.
    [[nodiscard]] static constexpr bool IsCSMCascadeWithin( const RenderStagePass& stagePass, const U8 maxCascade ) noexcept
    {
        return stagePass._stage == RenderStage::SHADOW &&
               stagePass._variant == static_cast<RenderStagePass::VariantType>( ShadowType::CSM ) &&
               to_base( stagePass._pass ) <= maxCascade;
    }

    [[nodiscard]] static constexpr bool IsWorldAOPass( const RenderStagePass& stagePass ) noexcept
    {
        return stagePass._stage == RenderStage::SHADOW &&
               stagePass._variant == WORLD_AO_VARIANT;
    }

    [[nodiscard]] static U16 WorldAOCullFlags() noexcept;

    /// Gives every local player's view its own world AO. Call on the main thread before the frame records anything.
    static void updateWorldAOViews(GFXDevice& context, U8 localPlayerCount);
    /// Renders at most one stale world AO level of a player's view and returns what shaders need to read all of them.
    [[nodiscard]] static const WorldAOLevelData& generateWorldAO(PlayerIndex playerPass, const WorldAOCacheKey& key, GFX::CommandBuffer& bufferInOut, GFX::MemoryBarrierCommand& memCmdInOut );

  protected:
      static bool commitLayerRange(Light& light);
      static bool tryReuseShadowMapsLocked(const Light& light);
      static void setDebugViewLightLocked(GFXDevice& context, Light* light);

  protected:
    struct ShadowLayerData {
        I64 _lightGUID = -1;
        U16 _lifetime = MAX_SHADOW_FRAME_LIFETIME;
        U16 _contentLayers = 0u;
    };
    using LayerLifetimeMask = vector<ShadowLayerData>;
    static Mutex s_shadowMapUsageLock;
    static std::array<LayerLifetimeMask, to_base(ShadowType::COUNT)> s_shadowMapLifetime;
    static std::array<std::unique_ptr<ShadowMapGenerator>, to_base(ShadowType::COUNT)> s_shadowMapGenerators;
    static std::array<std::unique_ptr<WorldAOGenerator>, Config::MAX_LOCAL_PLAYER_COUNT> s_worldAOGenerators;

    static std::array<RenderTargetHandle, to_base(ShadowType::COUNT)> s_shadowMaps;
    static std::array<RenderTargetHandle, to_base(ShadowType::COUNT)> s_shadowMapCaches;
    static vector<DebugView_ptr> s_debugViews;

    static Light* s_shadowPreviewLight;
    using ShadowCameraPool = vector<Camera*>;
    static std::array<U16, to_base(ShadowType::COUNT)> s_shadowPassIndex;
    static std::array<ShadowCameraPool, to_base(ShadowType::COUNT)> s_shadowCameras;
    static CSMSlotLayout s_csmLayout;
};

}  // namespace Divide

#endif //DVD_SHADOW_MAP_H_
