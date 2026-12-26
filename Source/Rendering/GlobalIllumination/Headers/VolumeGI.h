// Copyright (c) 2026 DIVIDE-Studio

#pragma once
#ifndef DVD_VOLUME_GI_H_
#define DVD_VOLUME_GI_H_

#include "LightingVolume.h"
#include "VolumeGeometry.h"
#include "VolumeSchedule.h"

#include "Core/Headers/PlatformContextComponent.h"
#include "Platform/Video/Headers/Commands.h"

namespace Divide
{
    class SceneEnvironmentProbePool;
    class SceneGraph;
    class ShaderProgram;
    struct LightDataBinding;

    FWD_DECLARE_MANAGED_CLASS( ShaderBuffer );

    /// Keeps the light probes of the scene's lighting volumes up to date, one volume per frame.
    class VolumeGI final : public PlatformContextComponent
    {
    public:
        enum class DebugView : U8
        {
            NONE = 0,
            WORLD,  ///< The simplified surfaces that the probes see
            PROBES, ///< The light stored in each probe
            COUNT
        };

        enum class VolumeState : U8
        {
            OFF = 0,
            TOO_FAR, ///< Other volumes use the probe memory
            LOADING,
            SETTLING,
            READY,
            COUNT
        };

        explicit VolumeGI( PlatformContext& context, std::atomic_uint& loadTasks );
        ~VolumeGI() override;

        /// Decides this frame's work. Main thread, once per frame, before any light data is uploaded.
        void update( const SceneEnvironmentProbePool& probes, const SceneGraph& graph, const float3& eye );
        /// Records that work. Only the first call after an update() does something.
        void record( const CameraSnapshot& cameraSnapshot, const LightDataBinding& lightData, GFX::CommandBuffer& bufferInOut );
        /// Draws the debug view over the finished picture. Call it outside any render pass.
        void drawDebugView( const CameraSnapshot& cameraSnapshot, GFX::CommandBuffer& bufferInOut );

        /// The volumes that a stage's shaders read, smallest first. Returns how many there are.
        U32 volumesForStage( RenderStage stage, std::span<LightingVolumeRecord, Config::LightingVolumes::MAX_ACTIVE_VOLUMES> recordsOut ) const noexcept;
        /// Null if global illumination is off. Otherwise every lit pass binds it, even without volumes.
        [[nodiscard]] ShaderBuffer* probeBuffer() const noexcept { return _probeBuffer.get(); }
        [[nodiscard]] bool usesAsyncCompute() const noexcept { return _quality == GIQuality::HIGH; }

        [[nodiscard]] VolumeState volumeState( I64 guid ) const noexcept;

        PROPERTY_RW( DebugView, debugView, DebugView::NONE );

    private:
        /// Everything that a probe's position depends on
        struct Placement
        {
            OBB _box{};
            F32 _edgeFade{ 0.f };
            LightingVolumeLayout _layout{};

            [[nodiscard]] bool operator==( const Placement& other ) const noexcept;
        };

        struct GeometryJob
        {
            VolumeGeometrySource _source;
            VolumeGeometry _geometry;
            Placement _placement;
            U64 _fingerprint{ 0u };
            std::atomic_bool _cancelled{ false };
            std::atomic_bool _done{ false };
        };

        struct Volume
        {
            Placement _wanted{};  ///< As authored now
            Placement _scanned{}; ///< At the last look for scene changes
            Placement _lit{};     ///< What the probes hold
            std::shared_ptr<GeometryJob> _job;
            ShaderBuffer_uptr _field;
            U64 _scannedFingerprint{ 0u };
            U64 _scannedRevision{ 0u };
            U64 _scanFrame{ 0u };
            U64 _fingerprint{ 0u };
            I64 _guid{ -1 };
            F32 _minimumLight{ 0.f };
            F32 _weight{ 0.f };
            F32 _distance{ 0.f };
            U32 _firstElement{ NO_ELEMENT };
            U32 _triangles{ 0u };
            U32 _step{ 0u };              ///< The next one
            U32 _epoch{ 0u };             ///< Rises when results still under way no longer apply
            U32 _waited{ 0u };
            U32 _skySteps{ 0u };          ///< Left to follow a changed sky quickly
            U32 _firstLooksStep{ U32_MAX };
            I32 _geometryRevision{ 0 };
            U16 _waitingScans{ 0u };
            bool _settled{ false };
            bool _captured{ false };
            bool _reflected{ false };     ///< Reflections were asked to capture its finished light
            bool _newGeometry{ false };

            [[nodiscard]] U32 probeCount() const noexcept { return _lit._layout.probeCount(); }
            [[nodiscard]] bool ready() const noexcept { return _field != nullptr && _firstElement != NO_ELEMENT; }
        };

        struct Request
        {
            Placement _placement{};
            I64 _guid{ -1 };
            F32 _minimumLight{ 0.f };
            F32 _distance{ 0.f };
            F32 _priority{ 0.f };
        };

        struct Plan
        {
            ShaderBuffer* _field{ nullptr };
            I64 _guid{ -1 };
            U32 _volume{ 0u }; ///< In _records
            U32 _update{ 0u };
            U32 _step{ 0u };
            U32 _options{ 0u };
            U32 _triangles{ 0u };
            U32 _probes{ 0u };
            F32 _budget{ 0.f };
            bool _capturing{ false };
            bool _updatesSky{ false };
            bool _runsAsync{ false };
        };

        /// Which volume an update belonged to, for its late results
        struct PastUpdate
        {
            I64 _guid{ -1 };
            U32 _update{ U32_MAX };
            U32 _epoch{ 0u };
            U32 _step{ 0u };
        };

        [[nodiscard]] const Volume* findVolume( I64 guid ) const noexcept;
        [[nodiscard]] Volume* findVolume( I64 guid ) noexcept;
        void collectResults() noexcept;
        void applyFeedback( const uint4& record ) noexcept;
        void finishLastUpdate() noexcept;
        void collectVolumes( const SceneEnvironmentProbePool& probes, const float3& eye );
        void refreshGeometry( const SceneGraph& graph );
        void scanGeometry( Volume& volume, const SceneGraph& graph );
        void adoptGeometry( Volume& volume );
        void placeBlocks();
        void createProbeBuffer( U32 elementCount );
        void fadeIn() noexcept;
        void planUpdate();
        void writeRecords() noexcept;
        static void Restart( Volume& volume ) noexcept;

        vector<Volume> _volumes;
        vector<Request> _requests;
        std::array<LightingVolumeRecord, Config::LightingVolumes::MAX_ACTIVE_VOLUMES> _records{};
        std::array<I32, Config::LightingVolumes::MAX_ACTIVE_VOLUMES> _previousLight{};
        std::array<std::array<uint4, Config::LightingVolumes::FEEDBACK_RECORDS>, Config::LightingVolumes::FEEDBACK_RECORDS> _feedback{}; ///< A copy of the whole buffer per update
        std::array<std::atomic_bool, Config::LightingVolumes::FEEDBACK_RECORDS> _feedbackReady{};
        std::array<PastUpdate, 16> _pastUpdates{};
        Plan _plan{};
        CapturePacer _pacer;
        GFX::BindPipelineCommand _updatePipeline;
        GFX::BindPipelineCommand _skyPipeline;
        std::array<GFX::BindPipelineCommand, 2> _debugPipelines{};
        std::array<Handle<ShaderProgram>, 2> _debugShaders{ INVALID_HANDLE<ShaderProgram>, INVALID_HANDLE<ShaderProgram> };
        Handle<ShaderProgram> _updateShader = INVALID_HANDLE<ShaderProgram>;
        Handle<ShaderProgram> _skyShader = INVALID_HANDLE<ShaderProgram>;
        ShaderBuffer_uptr _probeBuffer;
        ShaderBuffer_uptr _feedbackBuffer;
        const SceneGraph* _graph{ nullptr };
        U64 _asyncFromFrame{ 0u }; ///< New buffers reach the compute queue once a graphics submission has filled them
        D64 _lastSeconds{ 0. };
        size_t _scanCursor{ 0u };
        U32 _updateCounter{ 0u };
        U32 _recordCount{ 0u };
        U32 _skyRevision{ 0u };
        GIQuality _quality{ GIQuality::OFF };
        bool _limitReported{ false };
        bool _recaptureReflections{ false };
        std::atomic_bool _pending{ false }; ///< The plan waits to be recorded
    };

    FWD_DECLARE_MANAGED_CLASS( VolumeGI );
} // namespace Divide

#endif //DVD_VOLUME_GI_H_
