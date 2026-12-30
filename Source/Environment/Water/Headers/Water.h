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
#ifndef DVD_WATER_PLANE_H_
#define DVD_WATER_PLANE_H_

#include "Geometry/Shapes/Predefined/Headers/Quad3D.h"

#include "ECS/Components/Headers/RenderingComponent.h"
#include "Physics/Headers/PhysicsFluidSettings.h"

namespace Divide {

class Texture;
class Pipeline;
class StaticCamera;
class ShaderProgram;

namespace Attorney
{
    class WaterPlaneTestAccess;
}

DEFINE_NODE_TYPE(WaterPlane, SceneNodeType::TYPE_WATER)
{
   public:
    explicit WaterPlane( const ResourceDescriptor<WaterPlane>& descriptor );
    ~WaterPlane() override;

    static bool PointUnderwater(const SceneGraphNode* sgn, const float3& point) noexcept;
    /// The water surface as a clip plane: facing up keeps the scene above the surface, facing down keeps the scene below it. A positive offset keeps more.
    [[nodiscard]] static Plane<F32> SurfacePlane(const float3& surfacePositionW, const quatf& orientationW, bool facingUp, F32 offset) noexcept;
    /// Keeps the side of the surface away from the camera, plus Config::Water::REFRACTION_CLIP_MARGIN across the waterline
    [[nodiscard]] static Plane<F32> RefractionClipPlane(const float3& surfacePositionW, const quatf& orientationW, bool cameraUnderwater, F32 offset) noexcept;

    Handle<Quad3D> getQuad() const noexcept { return _plane; }

    void updatePlaneEquation(const SceneGraphNode* sgn,
                             Plane<F32>& plane,
                             bool reflection,
                             F32 offset) const;

    // width, length, depth
    const vec3<U32>& getDimensions() const noexcept;

    [[nodiscard]] U8 dirtyFlushMask() const noexcept override;
    [[nodiscard]] U8 dirtyFlushMaskForEvent( U8 eventMask ) const noexcept override;
    [[nodiscard]] bool extractWaterBodyData( const SceneGraphNode* sgn, WaterBodyData& dataOut ) const override;

    void saveToXML(const XML::Node& pt) const override;
    void loadFromXML(const XML::Node& pt)  override;

    PROPERTY_RW(FColour3, refractionTint);
    PROPERTY_RW(FColour3, waterDistanceFogColour);
    PROPERTY_R(F32, reflPlaneOffset, 0.0f);
    PROPERTY_R(F32, refrPlaneOffset, 0.0f);
    PROPERTY_RW(F32, specularShininess, 200.f);
    PROPERTY_RW(F32, shorelineWidth, 0.75f);
    PROPERTY_RW(F32, wetShoreHeight, 0.2f); ///< Height above the water, in metres, up to which the ground is wet. 0 keeps the shore dry
    /// Depth of water, in metres, at which the foam around anything touching the surface fades out
    PROPERTY_RW(F32, foamWidth, 0.5f);
    /// 0 disables the foam
    PROPERTY_RW(F32, foamIntensity, 0.5f);
    PROPERTY_RW(F32, waveHeightScale, 0.5f); ///< 1 matches the slopes of the wave normal map, 0 keeps the surface flat
    PROPERTY_RW(float2, noiseTile);
    PROPERTY_RW(float2, noiseFactor);
    PROPERTY_RW(float2, fogStartEnd);
    PROPERTY_RW(U16, blurKernelSize, 9u);
    PROPERTY_RW(bool, blurReflections, true);
    PROPERTY_RW(bool, blurRefractions, true);

    /// Buoyancy volume tuning read by the physics backend at frame start
    [[nodiscard]] const PhysicsFluidSettings& fluidSettings() const noexcept { return _fluidSettings; }
    void fluidSettings(const PhysicsFluidSettings& settings) noexcept { _fluidSettings = settings; }

   protected:
    friend class ResourceCache;
    template <typename T> friend struct ResourcePool;

    bool postLoad() override;
    bool unload() override;

   protected:
    void buildDrawCommands(SceneGraphNode* sgn, GenericDrawCommandContainer& cmdsOut) override;

    void postLoad(SceneGraphNode* sgn) override;
    void onEditorFieldsLoaded() override;

    void prepareRender(SceneGraphNode* sgn,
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
    void onEditorChange(std::string_view field) noexcept;

   private:
    friend class Attorney::WaterPlaneTestAccess;
    void registerEditorFields(PlatformContext& context);
    void updateGeometry();
    bool updateReflection(RenderCbkParams& renderParams, GFX::CommandBuffer& bufferInOut, GFX::MemoryBarrierCommand& memCmdInOut) const;
    bool updateRefraction(RenderCbkParams& renderParams, GFX::CommandBuffer& bufferInOut, GFX::MemoryBarrierCommand& memCmdInOut) const;
    void writeFoamEdge(const RenderCbkParams& renderParams, bool cameraUnderwater, GFX::CommandBuffer& bufferInOut) const;

   private:
    PhysicsFluidSettings _fluidSettings;
    vec3<U32> _dimensions{1u};
    Handle<Quad3D> _plane{ INVALID_HANDLE<Quad3D> };
    Handle<ShaderProgram> _foamEdgeProgram{ INVALID_HANDLE<ShaderProgram> };
    Pipeline* _foamEdgePipeline{ nullptr };
    Camera* _reflectionCam{ nullptr };
};

TYPEDEF_SMART_POINTERS_FOR_TYPE(WaterPlane);

}  // namespace Divide

#endif //DVD_WATER_PLANE_H_
