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
#ifndef DVD_MANAGERS_RENDER_PASS_MANAGER_H_
#define DVD_MANAGERS_RENDER_PASS_MANAGER_H_

#include "Core/Headers/KernelComponent.h"

#include "RenderStageSchedule.h"
#include "RenderViewSchedule.h"
#include "Geometry/Animations/Headers/SkinPaletteTable.h"
#include "Rendering/RenderPass/Headers/RenderPass.h"
#include "Rendering/RenderPass/Headers/RenderQueue.h"

#include "Platform/Video/Headers/RenderPackage.h"
#include "Rendering/RenderPass/Headers/RenderPassExecutor.h"

namespace Divide
{
    struct NodeTransformData;
    struct NodeMaterialData;
    struct PerPassData;
    struct RTDrawDescriptor;
    struct ShadowCasterBounds;

    class Camera;
    class SceneGraph;
    class RenderTarget;
    class SceneEnvironmentProbePool;
    class SkinPalettePass;
    class SkinnedVertexPool;

    enum class RenderStage : U8;

    struct RenderPassParams
    {
        enum class Flags : U8
        {
            DRAW_STATIC_NODES = 0,
            DRAW_DYNAMIC_NODES,
            DRAW_TRANSLUCENT_NODES,
            COUNT
        };

        FrustumClipPlanes _clippingPlanes;
        Rect<I32> _renderArea{ 0, 0, 0, 0 }; ///< Reflections only: draws only here unless empty, with a camera cropped to match
        float3 _minExtents{ 0.f, 0.f, 0.f };
        ShadowCasterBounds* _shadowBoundsFeedback{ nullptr };
        bool* _pendingShaderOut{ nullptr };
        bool* _dynamicNodesOut{ nullptr }; ///< Set when the pass sees a node that is not static, left untouched otherwise
        const SceneGraphNode* _sourceNode{ nullptr }; // Node that triggered the pass (a light for shadows, a reflector for reflection or refraction); may be null
        Str<64> _passName{};
        SceneGraphNode* _singleNodeRoot{ nullptr }; // Optional detached root borrowed for this pass.
        I64 _singleNodeRenderGUID{ -1 };  //-1 = none;
        /// Single node passes only: also draw the scene's sky behind the node
        bool _singleNodeIncludeSky{ false };
        I32 _maxLoD{ -1 }; //-1 = all

        RTDrawDescriptor _targetDescriptorPrePass{};
        RTDrawDescriptor _targetDescriptorMainPass{};

        RTClearDescriptor _clearDescriptorPrePass{};
        RTClearDescriptor _clearDescriptorMainPass{};

        RenderTargetID _target{ INVALID_RENDER_TARGET_ID };
        RenderTargetID _targetHIZ{ INVALID_RENDER_TARGET_ID };
        RenderTargetID _targetOIT{ INVALID_RENDER_TARGET_ID };
        RenderStagePass _stagePass{};


        U8 _drawMask = 1 << to_base( Flags::DRAW_DYNAMIC_NODES ) |
                       1 << to_base( Flags::DRAW_STATIC_NODES ) |
                       1 << to_base( Flags::DRAW_TRANSLUCENT_NODES );

        PlayerIndex _eyePlayer{ViewAttachment::NO_PLAYER}; // Set by RenderPassManager when the view uses this player's own camera
        bool _refreshLightData{true};
        U16 _cullFlags{to_base(CullOptions::DEFAULT_CULL_OPTIONS)};
        bool _useMSAA{false};
    };

    void SetDefaultDrawDescriptor(RenderPassParams& params);

    class RenderPassManager final : public KernelComponent
    {

        public:
        // Just an upper cap for containers. Increasing it will not break anything
        static constexpr U32 MAX_RENDER_PASSES = 16u;

        struct RenderParams
        {
            SceneRenderState* _sceneRenderState = nullptr;
            Rect<I32> _targetViewport = {};
            Time::ProfileTimer* _parentTimer = nullptr;
            PlayerIndex _playerPass = 0u; ///< Number of the view, not the slot of its player
        };

        explicit RenderPassManager( Kernel& parent, GFXDevice& context );
        ~RenderPassManager();

        void render( const RenderParams& params );
        /// The view was not drawn last frame or had another shape, so its next one starts like a camera cut
        void onViewChanged( const PlayerIndex view ) noexcept { _previousCameraGUID[view] = -1; }

        /// Add a new pass that will run once for each of the RenderStages specified
        /// dependencies: stages submitted to the GPU before this one.
        /// recordingDependencies: stages that must finish recording, or call releaseDependentStages, before this one records (subset of dependencies).
        RenderPass& setRenderPass( RenderStage renderStage, const vector<RenderStage>& dependencies = {}, const vector<RenderStage>& recordingDependencies = {} );

        [[nodiscard]] U32 getLastTotalBinSize( RenderStage renderStage ) const noexcept;
        [[nodiscard]] I32 drawCallCount( const RenderStage stage ) const noexcept
        {
            return _drawCallCount[to_base( stage )];
        }

        void doCustomPass( Camera* const camera, RenderPassParams params, GFX::CommandBuffer& bufferInOut, GFX::MemoryBarrierCommand& memCmdInOut );
        void beginViewBatch( RenderStage stage, PlayerIndex player, GFX::CommandBuffer& destination );
        void finishViewBatch( RenderStage stage, GFX::MemoryBarrierCommand& memCmdInOut );
        /// Lets the stages that depend on this one's recording start now instead of when it ends. Call it from the stage's own
        /// recording, once everything those stages read is in place.
        void releaseDependentStages( RenderStage stage );
        void postInit();

        [[nodiscard]] const SkinPalettePass& skinPalettes() const noexcept { return *_skinPalettes; }
        [[nodiscard]] const SkinnedVertexPool& skinnedVertices() const noexcept { return *_skinnedVertices; }

        private:
        void startRenderTasks( const RenderParams& params, TaskPool& pool, Task* parentTask );
        void logPerfMetrics();

        static constexpr U64 PERF_METRICS_LOG_INTERVAL = 64u;
        static constexpr size_t PERF_METRICS_TOP_GPU_PASSES = 48u;

        private:
        friend class RenderPassExecutor;
        [[nodiscard]] const RenderPass& getPassForStage( RenderStage renderStage ) const noexcept;

        private:
        GFXDevice& _context;

        RenderPassExecutor::OITCompositionShaders _oitCompositionShaders =
            create_array<to_base( RenderPassExecutor::OITCompositionVariant::COUNT )>( INVALID_HANDLE<ShaderProgram> );
        Handle<ShaderProgram> _gbufferResolveShader = INVALID_HANDLE<ShaderProgram>;
        Handle<ShaderProgram> _highlightFillShader = INVALID_HANDLE<ShaderProgram>;

        struct RenderPassData
        {
            Task* _workTask{ nullptr };
            std::unique_ptr<RenderPass> _pass{ nullptr };
            GFX::MemoryBarrierCommand _memCmd{};
            Handle<GFX::CommandBuffer> _cmdBuffer{ INVALID_HANDLE<GFX::CommandBuffer> };
        };

        struct ViewRecording;
        struct ViewBatch
        {
            GFX::CommandBuffer* _destination = nullptr;
            PlayerIndex _player = 0u;
            size_t _usedViews = 0u;
            size_t _viewCapacity = 0u;
            std::unique_ptr<ViewRecording[]> _views;
            RenderViewSchedule _schedule;
            std::array<RenderPassExecutor_uptr, RenderViewSchedule::LANE_COUNT> _lanes;
        };
        std::array<ViewBatch, to_base( RenderStage::COUNT )> _viewBatches;

        std::array<RenderPassData, to_base(RenderStage::COUNT)> _renderPassData{};
        RenderStageSchedule _stageSchedule;
        std::array<U8, to_base( RenderStage::COUNT )> _submissionOrder{};
        Animation::SkinPaletteTable _skinPaletteTable;
        std::unique_ptr<SkinPalettePass> _skinPalettes;
        std::unique_ptr<SkinnedVertexPool> _skinnedVertices;
        /// The frame whose skin palettes were written last
        U64 _skinPaletteFrame = U64_MAX;
        PlayerIndex _currentView = 0u;
        std::array<I64, Config::MAX_LOCAL_PLAYER_COUNT> _previousCameraGUID = create_array<Config::MAX_LOCAL_PLAYER_COUNT, I64>( -1 );

        std::array<RenderPassExecutor_uptr, to_base( RenderStage::COUNT )> _executors;
        std::array<Time::ProfileTimer*, to_base( RenderStage::COUNT )> _processCommandBufferTimer = create_array<to_base( RenderStage::COUNT ), Time::ProfileTimer*>( nullptr );
        /// Perf mode: CPU microseconds each stage task spent since the last metrics log. Each task writes only its own slot.
        std::array<U64, to_base( RenderStage::COUNT )> _stageRecordingUS = create_array<to_base( RenderStage::COUNT ), U64>( 0u );
        std::array<I32, to_base( RenderStage::COUNT )> _drawCallCount = create_array<to_base( RenderStage::COUNT ), I32>( 0 );
        U32 _stageRecordingFrames = 0u;

        Time::ProfileTimer* _renderPassTimer = nullptr;
        Time::ProfileTimer* _buildCommandBufferTimer = nullptr;
        Time::ProfileTimer* _processGUIDisplayTimer = nullptr;
        Time::ProfileTimer* _processGUISceneTimer = nullptr;
        Time::ProfileTimer* _flushCommandBufferTimer = nullptr;
        Time::ProfileTimer* _postFxRenderTimer = nullptr;
        Time::ProfileTimer* _blitToDisplayTimer = nullptr;
    };

} // namespace Divide

#endif //DVD_MANAGERS_RENDER_PASS_MANAGER_H_
