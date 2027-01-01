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
#ifndef DVD_SCENE_ENVIRONMENT_PROBE_POOL_H_
#define DVD_SCENE_ENVIRONMENT_PROBE_POOL_H_

#include "Scenes/Headers/SceneComponent.h"
#include "Platform/Video/Buffers/RenderTarget/Headers/RenderTarget.h"

namespace Divide {
class SceneGraphNode;
struct RenderPassParams;
struct RenderStagePass;

namespace GFX {
    class CommandBuffer;
    struct MemoryBarrierCommand;
}

FWD_DECLARE_MANAGED_STRUCT(DebugView);

class Camera;
class Pipeline;
class ShaderProgram;
class EnvironmentProbeComponent;
using EnvironmentProbeList = vector<EnvironmentProbeComponent*>;

class GFXDevice;
class SceneRenderState;
class SceneEnvironmentProbePool final : public SceneComponent {
public:
    enum class ComputationStages : U8 {
        MIP_MAP_SOURCE,
        FILTER_LIGHTING,
        COUNT
    };

    struct FilterResult
    {
        U32              _expected{ 0u };
        std::atomic_uint _issued{ 0u };
    };

    /// Each queued capture owns its source layer until its final read has been recorded.
    class FilterQueue
    {
    public:
        [[nodiscard]] bool pending( U16 layer ) const noexcept;
        /// The layer's filter is the next step, so draws recorded after that step read its new result
        [[nodiscard]] bool filtering( U16 layer ) const noexcept;
        void enqueue( U16 layer, I64 owner = 0 );
        [[nodiscard]] U16 ownedLayer( I64 owner ) const noexcept;
        [[nodiscard]] U16 sampleLayer( I64 owner ) const noexcept;
        [[nodiscard]] bool empty() const noexcept { return _layers.empty(); }
        [[nodiscard]] U16 front() const noexcept { return _layers.front(); }
        [[nodiscard]] ComputationStages stage() const noexcept { return _stage; }
        void advance();
        void finishFilter( U16 layer, FilterResult& resultInOut );

        [[nodiscard]] bool fitsOnDemand( size_t count ) const noexcept;
        void forgetLayer( U16 layer ) noexcept;
        /// Every capture taken so far stops being sampled until its layer is captured and filtered again
        void retireFiltered() noexcept;
        void beginPass() noexcept;
        [[nodiscard]] U16 allocateSlice( bool lock, U16 preferred, I64 owner ) noexcept;
        void unlockSlice( U16 slice ) noexcept;

    private:
        struct ProbeSlice
        {
            I64 _owner{ 0 };
            bool _filtered{ false };
            bool _hadFilteredPair{ false };
            bool _needsRepair{ false };
            bool _available{ true };
            bool _locked{ false };
            /// Queued before retireFiltered(): its result is not published
            bool _retired{ false };
        };

        std::array<ProbeSlice, Config::MAX_REFLECTIVE_PROBES_PER_PASS> _slices{};
        fixed_vector<U16, Config::MAX_REFLECTIVE_PROBES_PER_PASS + 1u, false> _layers;
        ComputationStages _stage{ ComputationStages::MIP_MAP_SOURCE };
    };

    SceneEnvironmentProbePool(Scene& parentScene) noexcept;
    ~SceneEnvironmentProbePool();

    static void Prepare();
    static void UpdateSkyLight(GFXDevice& context, GFX::CommandBuffer& bufferInOut, GFX::MemoryBarrierCommand& memCmdInOut);
    static void OnStartup(GFXDevice& context);
    static void OnShutdown(GFXDevice& context);
    static RenderTargetHandle ReflectionTarget() noexcept;
    static RenderTargetHandle PrefilteredTarget() noexcept;
    static RenderTargetHandle IrradianceTarget() noexcept;
    static RenderTargetHandle BRDFLUTTarget() noexcept;

    const EnvironmentProbeList& sortAndGetLocked(const float3& position);
    const EnvironmentProbeList& getLocked() const noexcept;

    void registerProbe(EnvironmentProbeComponent* probe);
    void unregisterProbe(const EnvironmentProbeComponent* probe);

    void lockProbeList() const noexcept;
    void unlockProbeList() const noexcept;

    void prepareDebugData();
    POINTER_RW(EnvironmentProbeComponent, debugProbe, nullptr);

    void onNodeUpdated(const SceneGraphNode& node) noexcept;

    static U16 AllocateSlice( bool lock, U16 preferred, I64 owner );
    void publishProbeLayers( GFXDevice& context ) const;
    [[nodiscard]] static U16 SampleLayer( const float3& position ) noexcept;
    static void UnlockSlice(U16 slice) noexcept;

    static void OnTimeOfDayChange(const SceneEnvironmentProbePool& probePool) noexcept;
    static void TrackCapture( RenderPassParams& paramsInOut, I64 owner ) noexcept;
    /// Recapture provisional content and retry interrupted probe work (decision 0036). After a content revision the
    /// sky light goes first: probe captures are lit by its filtered result. Until a probe's new capture is filtered,
    /// nodes inside it are lit by the sky light. Every probe is drawn again, whatever its update type.
    void redrawIfContentRevised() noexcept;

    [[nodiscard]] static bool DebuggingSkyLight() noexcept;
                  static void DebuggingSkyLight(bool state) noexcept;

    [[nodiscard]] static bool SkyLightNeedsRefresh() noexcept;
                  static void SkyLightNeedsRefresh(bool state) noexcept;
    /// Changes with every new sky light or lookup table for it
    [[nodiscard]] static U32  SkyLightRevision() noexcept;

    [[nodiscard]] static U16  SkyProbeLayerIndex() noexcept;
    /// True for the pass that renders the sky light's own cube map
    [[nodiscard]] static bool IsSkyLightCapture(RenderStagePass stagePass) noexcept;
    /// The prefiltered mip that holds full roughness. Shaders scale roughness by it to pick a mip.
    [[nodiscard]] static U32  RoughnessMipCount(U16 probeResolution) noexcept;

protected:
    friend class EnvironmentProbeComponent;
    void createDebugView(U16 layerIndex);
    static void ProcessEnvironmentMap( U16 layerID, I64 owner );

private:
    static bool LayerPending( U16 layer ) noexcept;
    static void ProcessEnvironmentMapInternal( U16 layerID, ComputationStages stage, GFX::CommandBuffer& bufferInOut );
    static void PrefilterEnvMap(const U16 layerID, GFX::CommandBuffer& bufferInOut);
    static void ComputeIrradianceMap(const U16 layerID, GFX::CommandBuffer& bufferInOut);

protected:
    mutable SharedMutex _probeLock;
    EnvironmentProbeList _envProbes;
    U32 _contentRevision{ 0u };
    /// The revised sky light's filter is not recorded yet, so the probes still wait for their own redraw
    bool _redrawAfterSkyLight{ false };
    /// The probes were drawn again in the frame the sky light's filter was recorded
    bool _redrawnWithSkyFilter{ false };
    /// That filter has to run again, so the probes are drawn again once it succeeds
    bool _redrawWhenSkyFiltered{ false };

    static vector<DebugView_ptr> s_debugViews;
    static bool s_debuggingSkyLight;
    static bool s_skyLightNeedsRefresh;
    static U32 s_skyLightRevision;
    /// A content revision is waiting for the sky light to be captured again
    static bool s_skyLightStale;

private:
    static RenderTargetHandle s_reflection;
    static RenderTargetHandle s_prefiltered;
    static RenderTargetHandle s_irradiance;
    static RenderTargetHandle s_brdfLUT;
    static Handle<ShaderProgram> s_previewShader;
    static Handle<ShaderProgram> s_irradianceComputeShader;
    static Handle<ShaderProgram> s_prefilterComputeShader;
    static Handle<ShaderProgram> s_lutComputeShader;
    static Pipeline*         s_pipelineCalcPrefiltered;
    static Pipeline*         s_pipelineCalcIrradiance;
    static bool s_lutTextureDirty;
};

FWD_DECLARE_MANAGED_CLASS(SceneEnvironmentProbePool);

} //namespace Divide

#endif //DVD_SCENE_ENVIRONMENT_PROBE_POOL_H_
