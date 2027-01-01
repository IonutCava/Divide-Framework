/*
   Copyright (c) 2018-2026 DIVIDE-Studio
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
#ifndef DVD_PARTICLE_EMITTER_H_
#define DVD_PARTICLE_EMITTER_H_

#include "ParticleSource.h"
#include "ParticleEmitterSettings.h"
#include "ParticleUpdater.h"
#include "Graphs/Headers/SceneNode.h"
#include "Platform/Video/Buffers/VertexBuffer/Headers/GPUBuffer.h"
#include "Platform/Video/Headers/GenericDrawCommand.h"

/// original source code:
/// https://github.com/fenbf/particles/blob/public/particlesCode
namespace Divide {

class Texture;

namespace Attorney
{
    class ParticleEmitterTestAccess;
}

DEFINE_NODE_TYPE( ParticleEmitter, SceneNodeType::TYPE_PARTICLE_EMITTER )
{
   public:
    explicit ParticleEmitter( const ResourceDescriptor<ParticleEmitter>& descriptor );
    ~ParticleEmitter() override;

    void prepareRender(SceneGraphNode* sgn,
                       RenderingComponent& rComp,
                       RenderPackage& pkg,
                       GFX::MemoryBarrierCommand& postDrawMemCmd,
                       RenderStagePass renderStagePass,
                       const CameraSnapshot& cameraSnapshot,
                       bool refreshData) override;


    void enableEmitter(bool state) noexcept;
    /// Queue once on the first source before simulation. Capacity overflow is dropped during emission.
    [[nodiscard]] bool queueBurst( U32 count ) noexcept;

    void setDrawImpostor(const bool state) noexcept { _drawImpostor = state; }

    [[nodiscard]] bool initData(const std::shared_ptr<ParticleData>& particleData);
    [[nodiscard]] bool applySettings(const ParticleEmitterSettings& settings);
    [[nodiscard]] const ParticleEmitterSettings& settings() const noexcept { return _settings; }
    void saveToXML(const XML::Node& tree) const override;
    void loadFromXML(const XML::Node& tree) override;
    void registerParticleEditorFields(PlatformContext& context);
    [[nodiscard]] bool applyPendingSettings(SceneGraphNode* node = nullptr);
    void onParticleEditorChange(std::string_view fieldName);

    /// SceneNode concrete implementations
    bool load( PlatformContext& context ) override;
    bool unload() override;

    void addUpdater(const std::shared_ptr<ParticleUpdater>& updater);
    void addSource(const std::shared_ptr<ParticleSource>& source);
    void releaseSources();

    [[nodiscard]] U32 getAliveParticleCount() const noexcept;
    [[nodiscard]] U64 emittedCount() const noexcept;
    [[nodiscard]] U64 droppedCount() const noexcept;
    [[nodiscard]] U64 retiredCount() const noexcept { return _particles ? _particles->retiredCount() : 0u; }
    [[nodiscard]] U64 uploadedBytes() const noexcept { return _uploadedBytes.load(std::memory_order_relaxed); }
    [[nodiscard]] U64 uploadOverflowCount() const noexcept { return _uploadOverflowCount.load(std::memory_order_relaxed); }
    [[nodiscard]] bool boundsInWorldSpace() const noexcept override { return true; }

   protected:
    struct ParticleInstance
    {
        std::array<F32, 4u> _positionSize;
        /// Holds the encoded velocity and age instead for emitters with a velocity shutter
        UColour4 _colour;
    };
    static_assert(sizeof(ParticleInstance) == 4u * sizeof(F32) + sizeof(UColour4));
    using ParticleBufferHandles = std::array<GPUBuffer::Handle, 3u>; // geometry, instances, indices
    struct ParticleUpload
    {
        GPUBuffer_ptr _instances;
        ParticleBufferHandles _handles{};
        GenericDrawCommandContainer _commands;
        BufferLock _lock{};
        bool _uploaded = false;
        bool _commandsPrepared = false;
    };

    struct ParticleFrameUploads
    {
        ParticleUpload _shared;
        ParticleUpload _forward;
        std::optional<float3> _forwardAxis;
        U64 _frame = U64_MAX;
    };

    void sceneUpdate(U64 deltaTimeUS,
                     SceneGraphNode* sgn,
                     SceneState& sceneState) override;

    void buildDrawCommands(SceneGraphNode* sgn, GenericDrawCommandContainer& cmdsOut) override;

    [[nodiscard]] ParticleUpload& getUpload(U64 frame, const float3* forwardAxis);
    void packInstances(const ParticleData& data, const float3* forwardAxis, U32 count);
    static void ApplyParticleTexture(Material& material, const string& textureName);

   private:
    friend class Attorney::ParticleEmitterTestAccess;
    std::shared_ptr<ParticleData> _particles;
    ParticleEmitterSettings _settings{};
    ParticleEmitterSettings _appliedSettings{};
    bool _settingsInitialized = false;
    bool _settingsDirty = false;
    U32 _geometryIndexCount = 0u;
    F32 _geometryRadius = 0.f;
    /// Largest velocity component of the live particles, so the encoded velocities use their whole range
    F32 _velocityRange = 0.f;

    vector<std::shared_ptr<ParticleSource>> _sources;
    vector<std::shared_ptr<ParticleUpdater>> _updaters;

    /// create particles
    bool _enabled = false;
    /// draw the impostor?
    bool _drawImpostor = false;

    GPUBuffer_ptr _geometryBuffer;
    GPUBuffer_ptr _indexBuffer;
    GFXDevice* _particleGFX = nullptr;
    std::array<BufferLock, 2> _geometryLocks{};
    bool _restartIndices = false;
    vector<std::pair<F32, U32>> _sortKeys;
    vector<ParticleInstance> _packedInstances;
    std::atomic<U64> _uploadedBytes{0u};
    std::atomic<U64> _uploadOverflowCount{0u};
    std::array<ParticleFrameUploads, Config::MAX_FRAMES_IN_FLIGHT> _frameUploads;
    Mutex _particleRenderLock;

};

TYPEDEF_SMART_POINTERS_FOR_TYPE(ParticleEmitter);

}  // namespace Divide

#endif //DVD_PARTICLE_EMITTER_H_
