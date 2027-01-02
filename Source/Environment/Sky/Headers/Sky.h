/*
   Copyright (c) 2018 DIVIDE-Studio
   Copyright (c) 2009 Ionut Cava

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
#ifndef DVD_SKY_H_
#define DVD_SKY_H_

#include "CloudDrift.h"
#include "Sun.h"
#include "Graphs/Headers/SceneNode.h"
#include "Utility/Headers/Colours.h"
#include "Platform/Video/Textures/Headers/SamplerDescriptor.h"

namespace Divide {

namespace Attorney
{
    class SkyTestAccess;
}

class GFXDevice;
struct PushConstantsStruct;

namespace GFX
{
    class CommandBuffer;
}

class CloudShadowMap;
class Light;
class Texture;
class Sphere3D;
class ShaderProgram;

FWD_DECLARE_MANAGED_CLASS(SceneGraphNode);

enum class RenderStage : U8;

enum class RebuildCommandsState : U8 
{
    NONE,
    REQUESTED,
    DONE
};

/// Moves the clouds with the scene wind. Wraps at the distance the cloud textures repeat over, so the offset keeps its
/// precision in long sessions and a change of wind never makes the clouds jump.
[[nodiscard]] float2 AdvanceCloudOffset( float2 offset, float2 windDirectionXZ, F32 windSpeed, F32 cloudWindSpeed, F32 deltaSeconds ) noexcept;

/// Moves the cloud noise up through the clouds, which changes their shape without moving them. Wraps like the wind offset.
[[nodiscard]] F32 AdvanceCloudShape( F32 offset, F32 shapeSpeed, F32 deltaSeconds ) noexcept;

DEFINE_NODE_TYPE( Sky, SceneNodeType::TYPE_SKY )
{
   public:
    explicit Sky( const ResourceDescriptor<Sky>& descriptor );
    ~Sky() override;

    static void OnStartup(PlatformContext& context);
    // Returns the sun position and intensity details for the specified date-time
    const SunInfo& setDateTime(struct tm *dateTime) noexcept;
    const SunInfo& setGeographicLocation(SimpleLocation location) noexcept;
    const SunInfo& setDateTimeAndLocation(struct tm *dateTime, SimpleLocation location, D64 secondsAfter = 0.0) noexcept;

    [[nodiscard]] SimpleTime GetTimeOfDay() const noexcept;
    [[nodiscard]] SimpleLocation GetGeographicLocation() const noexcept;

    [[nodiscard]] const SunInfo& getCurrentDetails() const;
    [[nodiscard]] float3 getSunPosition(F32 radius = 1.f) const;
    [[nodiscard]] float3 getSunDirection(F32 radius = 1.f) const;
    [[nodiscard]] bool isDay() const;

    PROPERTY_R(Atmosphere, atmosphere);
    PROPERTY_R(Atmosphere, defaultAtmosphere);
    PROPERTY_R(Atmosphere, initialAtmosphere);
    PROPERTY_R(bool, enableProceduralClouds, true);
    PROPERTY_R(bool, use);
    PROPERTY_R(bool, useDaySkybox, true);
    PROPERTY_R(bool, useNightSkybox, true);
    PROPERTY_R(F32,  moonScale, 0.5f);
    PROPERTY_R(F32,  exposure, 0.11f);
    PROPERTY_R(F32,  moonlightIntensity, Config::DayNight::DEFAULT_MOONLIGHT_INTENSITY); ///< Share of the sun light's intensity that the full moon gives
    PROPERTY_R(U16,  rayCount, 128u);
    PROPERTY_R(FColour4, moonColour, DefaultColours::WHITE);
    PROPERTY_R(FColour4, moonlightColour, (FColour4{ 0.55f, 0.75f, 1.f, 1.f })); ///< Multiplied by the moon's own colour, so a black moon gives no light
    PROPERTY_R(FColour4, nightSkyColour, DefaultColours::BLACK);
    /// Tints the visible sky below the horizon
    PROPERTY_R(FColour4, groundColour, DefaultColours::WHITE);
    /// Average share of light the scene's ground reflects. Only the sky light uses it.
    PROPERTY_R(FColour4, groundAlbedo, FColour4( 0.14f, 0.13f, 0.1f, 1.f ));
    /// Strength of the night sky in the sky light, for a night that is easier to see in than it is. The visible sky keeps its look.
    PROPERTY_R(F32,  nightSkyLight, 1.f);
    PROPERTY_R(SamplerDescriptor, skyboxSampler);
    PROPERTY_R(float2, cloudOffset, VECTOR2_ZERO);
    PROPERTY_R(F32, cloudShapeOffset, 0.f);
    PROPERTY_R(U32, cloudJumps, 0u); ///< See CloudShadowKey

    void setAtmosphere(const Atmosphere& atmosphere);
    void setCloudClock(std::optional<D64> seconds) noexcept; ///< See Scene::setCloudClock
    void redrawCloudShadows() noexcept; ///< All of them in the next frame, for a sun or clouds that jumped
    void enableProceduralClouds(bool val);
    void useDaySkybox(bool val);
    void useNightSkybox(bool val);
    void moonScale(F32 val);
    void moonlightIntensity(F32 val);
    void nightSkyLight(F32 val);
    void exposure(F32 val);
    void rayCount(U16 val);
    void moonColour(FColour4 val);
    void nightSkyColour(FColour4 val);
    void groundColour(FColour4 val);

    [[nodiscard]] Handle<Texture> activeSkyBox() const noexcept;

    /// What shaders need to look the cloud shadows up, see dvd_cloudShadow in sceneData.cmn. The clouds shade the given directional
    /// light, the one the sky controls. Without one there are no shadows.
    [[nodiscard]] float4 cloudShadowDetails( const Light* light ) const noexcept;
    /// For every rendered view, before anything is lit: brings the sky's cloud shadow map up to date and binds it. Takes no sky or no light as well.
    /// sceneTimeUS is the scene's run time.
    static void PrepareCloudShadows( Sky* sky, const Light* light, U64 sceneTimeUS, GFX::CommandBuffer& bufferInOut );

   protected:
    friend class ResourceCache;
    template <typename T> friend struct ResourcePool;

    bool postLoad() override;
    bool unload() override;

   protected:
    void postLoad(SceneGraphNode* sgn) override;
    void onEditorFieldsLoaded() override;

    void sceneUpdate(U64 deltaTimeUS, SceneGraphNode* sgn, SceneState& sceneState) override;

    void buildDrawCommands(SceneGraphNode* sgn, GenericDrawCommandContainer& cmdsOut) override;

    void prepareRender( SceneGraphNode* sgn,
                        RenderingComponent& rComp,
                        RenderPackage& pkg,
                        GFX::MemoryBarrierCommand& postDrawMemCmd,
                        RenderStagePass renderStagePass,
                        const CameraSnapshot& cameraSnapshot,
                        bool refreshData) override;

   protected:
    template <typename T>
    friend class ImplResourceLoader;

    bool load( PlatformContext& context ) override;

    void setSkyShaderData( RenderStagePass renderStagePass, PushConstantsStruct& constantsInOut);

    friend class Attorney::SkyTestAccess;
    void registerEditorFields( PlatformContext& context );
    /// Strength left of the cloud shadows with the sun in that direction
    [[nodiscard]] F32 cloudShadowStrength( const Light* light ) const noexcept;

protected:
    Sun _sun;
    Handle<Texture> _skybox{ INVALID_HANDLE<Texture> };
    Handle<Texture> _weatherTex{ INVALID_HANDLE<Texture> };
    Handle<Texture> _curlNoiseTex{ INVALID_HANDLE<Texture> };
    Handle<Texture> _worlNoiseTex{ INVALID_HANDLE<Texture> };
    Handle<Texture> _perlWorlNoiseTex{ INVALID_HANDLE<Texture> };
    SamplerDescriptor _cloudSampler{};
    std::unique_ptr<CloudShadowMap> _cloudShadowMap;
    CloudClock _cloudClock{};
    std::optional<D64> _cloudSeconds{}; ///< Unset while the clouds follow the scene's own time
    Handle<Sphere3D> _sky{ INVALID_HANDLE<Sphere3D> };
    U32  _diameter{1u};
    bool _atmosphereChanged{true};
};

TYPEDEF_SMART_POINTERS_FOR_TYPE(Sky);

}  // namespace Divide

#endif //DVD_SKY_H_
