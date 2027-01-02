// Copyright (c) 2026 DIVIDE-Studio

#include "Headers/ParticleEmitter.h"


#include "Core/Headers/Configuration.h"
#include "Core/Resources/Headers/ResourceCache.h"

#include "Scenes/Headers/Scene.h"
#include "Platform/Video/Headers/GFXDevice.h"
#include "Platform/Video/Headers/RenderPackage.h"
#include "Platform/Video/Headers/RenderStateBlock.h"
#include "Core/Headers/PlatformContext.h"
#include "Graphs/Headers/SceneGraphNode.h"
#include "Scenes/Headers/SceneState.h"
#include "Geometry/Material/Headers/Material.h"
#include "Rendering/Camera/Headers/Camera.h"
#include "ECS/Components/Headers/RenderingComponent.h"
#include "ECS/Components/Headers/BoundsComponent.h"
#include "ECS/Components/Headers/TransformComponent.h"
#include "Platform/Video/Buffers/VertexBuffer/Headers/GPUBuffer.h"

#include "Platform/File/Headers/FileManagement.h"

namespace Divide
{
namespace
{
    constexpr U32 g_particleGeometryBuffer = 0;
    constexpr U32 g_particleInstanceBuffer = g_particleGeometryBuffer + 1;
    /// Velocity bytes run from 1 to 255 with rest at 128. Matches the decoding in particles.glsl
    constexpr F32 g_velocityByteRange = 127.f;

    [[nodiscard]] vector<U32> ParticleGeometryIndices(const vector<float3>& vertices, const vector<U32>& indices)
    {
        if (!indices.empty())
        {
            return indices;
        }

        vector<U32> result(vertices.size());
        for (U32 i = 0u; i < result.size(); ++i)
        {
            result[i] = i;
        }
        return result;
    }
}

ParticleEmitter::ParticleEmitter( const ResourceDescriptor<ParticleEmitter>& descriptor )
    : SceneNode(descriptor,
                GetSceneNodeType<ParticleEmitter>(),
                to_base(ComponentType::TRANSFORM) |
                to_base(ComponentType::BOUNDS) |
                to_base(ComponentType::RENDERING))
{
    renderState().addToDrawExclusionMask(RenderStage::SHADOW);
    renderState().addToDrawExclusionMask(RenderStage::COUNT, RenderPassType::PRE_PASS);
}

ParticleEmitter::~ParticleEmitter()
{
    releaseSources();
    DIVIDE_ASSERT(_particles == nullptr);
}

bool ParticleEmitter::load( PlatformContext& context )
{
    if (!SceneNode::load(context))
    {
        return false;
    }
    _particleGFX = &context.gfx();
    registerParticleEditorFields(context);
    return true;
}

ParticleEmitter::ParticleUpload& ParticleEmitter::getUpload(const U64 frame, const float3* forwardAxis)
{
    ParticleFrameUploads& uploads = _frameUploads[frame % _frameUploads.size()];
    if (uploads._frame != frame)
    {
        uploads._frame = frame;
        uploads._shared._uploaded = uploads._forward._uploaded = false;
        uploads._shared._commandsPrepared = uploads._forward._commandsPrepared = false;
        uploads._forwardAxis.reset();
    }
    if (forwardAxis != nullptr)
    {
        if (!uploads._forwardAxis || *uploads._forwardAxis == *forwardAxis)
        {
            uploads._forwardAxis = *forwardAxis;
            return uploads._forward;
        }
        _uploadOverflowCount.fetch_add(1u, std::memory_order_relaxed);
    }
    return uploads._shared;
}

bool ParticleEmitter::initData(const std::shared_ptr<ParticleData>& particleData)
{
    if (!particleData || !_particleGFX)
    {
        return false;
    }
    const U32 particleCount = particleData->totalCount();
    const auto& geometry = particleData->particleGeometryVertices();
    const vector<U32> indices = ParticleGeometryIndices(geometry, particleData->particleGeometryIndices());
    const PrimitiveTopology topology = particleData->particleGeometryType();
    const bool strip = topology == PrimitiveTopology::TRIANGLE_STRIP;
    U32 required = to_U32(ParticleDataProperties::PROPERTIES_POS) | to_U32(ParticleDataProperties::PROPERTIES_COLOR);
    for (const auto& source : _sources)
    {
        required |= source->requiredChannels();
    }
    for (const auto& updater : _updaters)
    {
        required |= updater->requiredChannels();
    }
    if (particleCount == 0u || particleCount > Config::Particles::MAX_AUTHORED_CAPACITY ||
        particleData->_position.size() < particleCount ||
        !particleData->hasChannels(required) ||
        particleData->_colour.size() < particleCount || particleData->_misc.size() < particleCount ||
        geometry.empty() || (!strip && topology != PrimitiveTopology::TRIANGLES) || indices.size() < 3u ||
        (!strip && indices.size() % 3u != 0u) ||
        !std::all_of(indices.begin(), indices.end(), [&](const U32 i) { return i < geometry.size() || (strip && i == U32_MAX); }))
    {
        return false;
    }

    GFXDevice& gfx = *_particleGFX;
    GPUBuffer_ptr geometryBuffer = gfx.newGPUBuffer(1u, Util::StringFormat("{}_geometry", resourceName()).c_str());
    GPUBuffer_ptr indexBuffer = gfx.newGPUBuffer(1u, Util::StringFormat("{}_indices", resourceName()).c_str());
    GPUBuffer::SetBufferParams params{};
    params._elementCount = to_U32(geometry.size());
    params._elementSize = sizeof(float3);
    params._usageType = BufferUsageType::VERTEX_BUFFER;
    params._updateFrequency = BufferUpdateFrequency::OCCASIONAL;
    params._bindIdx = g_particleGeometryBuffer;
    params._initialData = { const_cast<float3*>(geometry.data()), geometry.size() * sizeof(float3) };
    const BufferLock geometryLock = geometryBuffer->setBuffer(params);
    params._elementCount = to_U32(indices.size());
    params._elementSize = sizeof(U32);
    params._usageType = BufferUsageType::INDEX_BUFFER;
    params._initialData = { const_cast<U32*>(indices.data()), indices.size() * sizeof(U32) };
    const BufferLock indexLock = indexBuffer->setBuffer(params);

    decltype(_frameUploads) frameUploads{};
    params._elementCount = particleCount;
    params._usageType = BufferUsageType::VERTEX_BUFFER;
    params._updateFrequency = BufferUpdateFrequency::OFTEN;
    params._initialData = {};
    params._elementSize = sizeof(ParticleInstance);
    params._bindIdx = g_particleInstanceBuffer;
    for (ParticleFrameUploads& frame : frameUploads)
    {
        for (ParticleUpload* upload : { &frame._shared, &frame._forward })
        {
            upload->_instances = gfx.newGPUBuffer(1u, Util::StringFormat("{}_instances", resourceName()).c_str());
            DIVIDE_UNUSED(upload->_instances->setBuffer(params));
            upload->_handles = { geometryBuffer->_handle, upload->_instances->_handle, indexBuffer->_handle };
        }
    }

    AttributeMap vertexFormat{};
    {
        AttributeDescriptor& desc = vertexFormat._attributes[to_base(AttribLocation::POSITION)];
        desc._vertexBindingIndex = g_particleGeometryBuffer;
        desc._componentsPerElement = 3u;
        desc._dataType = GFXDataFormat::FLOAT_32;

        auto& vertBinding = vertexFormat._vertexBindings.emplace_back();
        vertBinding._bufferBindIndex = desc._vertexBindingIndex;
        vertBinding._strideInBytes = 3 * sizeof(F32);
    }
    {
        AttributeDescriptor& desc = vertexFormat._attributes[to_base(AttribLocation::NORMAL)];
        desc._vertexBindingIndex = g_particleInstanceBuffer;
        desc._componentsPerElement = 4u;
        desc._dataType = GFXDataFormat::FLOAT_32;
        desc._normalized = false;
        desc._strideInBytes = offsetof(ParticleInstance, _positionSize);
        
        auto& vertBinding = vertexFormat._vertexBindings.emplace_back();
        vertBinding._bufferBindIndex = desc._vertexBindingIndex;
        vertBinding._strideInBytes = sizeof(ParticleInstance);
        vertBinding._perVertexInputRate = false;
    }
    {
        AttributeDescriptor& desc = vertexFormat._attributes[to_base(AttribLocation::COLOR)];
        desc._vertexBindingIndex = g_particleInstanceBuffer;
        desc._componentsPerElement = 4u;
        desc._dataType = GFXDataFormat::UNSIGNED_BYTE;
        desc._normalized = true;
        desc._strideInBytes = offsetof(ParticleInstance, _colour);
    }

    // Settings rebuilds keep the template so the node's material instance stays valid.
    Handle<Material> matHandle = getMaterialTemplate();
    if (matHandle == INVALID_HANDLE<Material>)
    {
        matHandle = CreateResource(ResourceDescriptor<Material>(Util::StringFormat("Material_particles_{}", resourceName()).c_str()));
        Material* mat = Get(matHandle);
        if (mat == nullptr)
        {
            return false;
        }
        mat->properties().shadingMode(ShadingMode::FLAT);
        mat->properties().isInstanced(true);
        mat->computeRenderStateCBK([](Material*, RenderStagePass, RenderStateBlock& state)
        {
            state._cullMode = CullMode::NONE;
            state._depthWriteEnabled = false;
            state._zFunc = ComparisonFunction::LEQUAL;
        });

        // Its shaders handle or ignore the material debug views themselves
        mat->debugViewPrograms( false );
        mat->computeShaderCBK([](Material*, RenderStagePass)
        {
            ShaderProgramDescriptor program{};
            program._name = "particles";
            program._modules.emplace_back(ShaderType::VERTEX, "particles.glsl");
            program._modules.emplace_back(ShaderType::FRAGMENT, "particles.glsl");
            return program;
        });
        mat->setPipelineLayout(topology, vertexFormat);
        setMaterialTemplate(matHandle, vertexFormat);
    }
    Material* mat = Get(matHandle);
    mat->setPipelineLayout(topology, vertexFormat);
    ApplyParticleTexture(*mat, particleData->_textureFileName);

    _sortKeys.resize(particleCount);
    _packedInstances.resize(particleCount);
    _geometryLocks = { geometryLock, indexLock };
    _frameUploads = MOV(frameUploads);
    _geometryBuffer = MOV(geometryBuffer);
    _indexBuffer = MOV(indexBuffer);
    _particles = particleData;
    _geometryIndexCount = to_U32(indices.size());
    F32 radiusSquared = 0.f;
    for (const float3& vertex : geometry)
    {
        radiusSquared = std::max(radiusSquared, vertex.x * vertex.x + vertex.y * vertex.y);
    }
    _geometryRadius = std::sqrt(radiusSquared);
    _restartIndices = std::find(indices.begin(), indices.end(), U32_MAX) != indices.end();
    _settings._capacity = particleCount;
    _appliedSettings._capacity = particleCount;

    return true;
}

void ParticleEmitter::releaseSources()
{
    for (const std::shared_ptr<ParticleSource>& source : _sources)
    {
        if (source)
        {
            source->detach();
        }
    }
    _sources.clear();
}

void ParticleEmitter::ApplyParticleTexture(Material& material, const string& textureName)
{
    if (textureName.empty())
    {
        if (material.getTexture(TextureSlot::UNIT0) != INVALID_HANDLE<Texture>)
        {
            material.setTexture(TextureSlot::UNIT0, INVALID_HANDLE<Texture>, {}, TextureOperation::NONE);
        }
        return;
    }

    ResourceDescriptor<Texture> texture(textureName.c_str());
    texture.assetName(textureName.c_str());
    texture.assetLocation(Paths::g_texturesLocation);
    texture._propertyDescriptor._texType = TextureType::TEXTURE_2D_ARRAY;
    texture._propertyDescriptor._packing = GFXImagePacking::NORMALIZED_SRGB;
    material.setTexture(TextureSlot::UNIT0, texture, {}, TextureOperation::MULTIPLY, true);
}

bool ParticleEmitter::unload()
{
    releaseSources();
    _updaters.clear();
    _particles.reset();
    _frameUploads = {};
    _geometryBuffer.reset();
    _indexBuffer.reset();
    _particleGFX = nullptr;

    return SceneNode::unload();
}

void ParticleEmitter::buildDrawCommands(SceneGraphNode* sgn, GenericDrawCommandContainer& cmdsOut)
{
    if (_geometryIndexCount > 0u)
    {

        RenderingComponent* renderable = sgn->get<RenderingComponent>();
        renderable->primitiveRestartRequired(_restartIndices);
        renderable->setIndexBufferElementOffset(_indexBuffer->firstIndexOffsetCount());
        GenericDrawCommand& cmd = cmdsOut.emplace_back();
        toggleOption(cmd, CmdRenderOptions::RENDER_INDIRECT);

        cmd._cmd.indexCount = _geometryIndexCount;
    }

    SceneNode::buildDrawCommands(sgn, cmdsOut);
}

void ParticleEmitter::packInstances(const ParticleData& data, const float3* forwardAxis, const U32 count)
{
    PROFILE_SCOPE_AUTO(Profiler::Category::Graphics);
    const bool streaks = _appliedSettings._velocityShutter > 0.f && !data._velocity.empty();
    const F32 velocityScale = g_velocityByteRange / std::max(_velocityRange, EPSILON_F32);
    const auto pack = [this, &data, streaks, velocityScale](const U32 outputIndex, const U32 particleIndex)
    {
        const float4& position = data._position[particleIndex];
        UColour4 colour;
        if (streaks)
        {
            // The vertex shader blends the authored colours by age, so the instance does not grow
            const float4& velocity = data._velocity[particleIndex];
            const auto encode = [velocityScale](const F32 component)
            {
                return to_U8(std::clamp(std::round(component * velocityScale), -g_velocityByteRange, g_velocityByteRange) + 128.f);
            };
            colour.set(encode(velocity.x), encode(velocity.y), encode(velocity.z),
                       to_U8(std::round(std::clamp(data._misc[particleIndex].y, 0.f, 1.f) * 255.f)));
        }
        else
        {
            colour = Util::ToByteColour(data._colour[particleIndex]);
        }
        _packedInstances[outputIndex] = { {position.x, position.y, position.z, position.w}, colour };
    };
    if (forwardAxis)
    {
        for (U32 i = 0u; i < count; ++i)
        {
            _sortKeys[i] = { -data._position[i].xyz.dot(*forwardAxis), i };
        }
        std::sort(_sortKeys.begin(), _sortKeys.begin() + count);
        for (U32 i = 0u; i < count; ++i)
        {
            pack(i, _sortKeys[i].second);
        }
    }
    else
    {
        for (U32 i = 0u; i < count; ++i)
        {
            pack(i, i);
        }
    }
}

void ParticleEmitter::prepareRender(SceneGraphNode* sgn,
                                    RenderingComponent& rComp,
                                    RenderPackage& pkg,
                                    GFX::MemoryBarrierCommand& postDrawMemCmd,
                                    const RenderStagePass renderStagePass,
                                    const CameraSnapshot& cameraSnapshot,
                                    const bool refreshData)
{
    static const GenericDrawCommandContainer empty;
    const U32 count = getAliveParticleCount();
    if (!_enabled || !_geometryIndexCount || !count)
    {
        pkg.drawCommandsOverride(&empty);
    }
    else
    {
        LockGuard<Mutex> renderLock(_particleRenderLock);
        const float3 axis = cameraSnapshot._viewMatrix.getForwardVec();
        const bool sort = renderStagePass._passType == RenderPassType::TRANSPARENCY_PASS;
        const U64 frame = GFXDevice::FrameCount();
        ParticleUpload& upload = getUpload(frame, sort ? &axis : nullptr);
        if (!upload._commandsPrepared)
        {
            rComp.drawCommands().copyTo(upload._commands);
            for (GenericDrawCommand& cmd : upload._commands)
            {
                cmd._cmd.instanceCount = count;
                cmd._sourceBuffers = upload._handles.data();
                cmd._sourceBuffersCount = to_U16(upload._handles.size());
            }
            upload._commandsPrepared = true;
        }
        pkg.drawCommandsOverride(&upload._commands);
        if (!refreshData)
        {
            if (!upload._uploaded)
            {
                const auto& uploads = _frameUploads[frame % _frameUploads.size()];
                packInstances(*_particles, &upload == &uploads._forward ? &axis : nullptr, count);
                upload._lock = upload._instances->updateBuffer(0u, count, _packedInstances.data());
                _uploadedBytes.fetch_add(to_U64(count) * sizeof(ParticleInstance), std::memory_order_relaxed);
                upload._uploaded = true;
            }
            for (const auto& lock : _geometryLocks)
            {
                postDrawMemCmd._bufferLocks.push_back(lock);
            }
            postDrawMemCmd._bufferLocks.push_back(upload._lock);
        }
    }

    PushConstantsStruct& fastData = pkg.pushConstantsCmd()._fastData;
    fastData.data[0]._vec[0].set(_appliedSettings._softDistance,
                                 _appliedSettings._skyMask ? 1.f : 0.f,
                                 _appliedSettings._emissionGain,
                                 _appliedSettings._localLightGain);
    // Travel per velocity byte. Above zero for every streak emitter, which tells the shader what the colour bytes hold
    const bool streaks = _appliedSettings._velocityShutter > 0.f && _particles && !_particles->_velocity.empty();
    const F32 travelPerStep = streaks ? _appliedSettings._velocityShutter * std::max(_velocityRange, EPSILON_F32) / g_velocityByteRange : 0.f;
    fastData.data[0]._vec[1].set(travelPerStep, _appliedSettings._nearFade.x, _appliedSettings._nearFade.y, _appliedSettings._flameHeight);
    if (_appliedSettings._flameHeight > 0.f)
    {
        // Flames have their own colours. The seed stays small enough for a float to hold it exactly.
        fastData.data[0]._vec[2].set(to_F32(_appliedSettings._seed & 0xFFFFu), 0.f, 0.f, 0.f);
    }
    else
    {
        fastData.data[0]._vec[2] = _appliedSettings._colourStart;
    }
    fastData.data[0]._vec[3] = _appliedSettings._colourEnd;
    SceneNode::prepareRender(sgn, rComp, pkg, postDrawMemCmd, renderStagePass, cameraSnapshot, refreshData);
}


void ParticleEmitter::sceneUpdate(const U64 deltaTimeUS,
                                  SceneGraphNode* sgn,
                                  SceneState& sceneState)
{
    PROFILE_SCOPE("CPU particle simulation", Profiler::Category::Scene);

    if (_enabled && _particles != nullptr)
    {
        const TransformComponent* transform = sgn->get<TransformComponent>();
        ParticleData& data = *_particles;
        const U32 beforeEmission = data.aliveCount();

        for (const std::shared_ptr<ParticleSource>& source : _sources)
        {
            source->updateTransform(transform->getWorldPosition(),
                                    transform->getWorldOrientation(),
                                    transform->getWorldScale());
            source->emit(deltaTimeUS, _particles);
        }

        if (!data._acceleration.empty())
        {
            eastl::fill_n(data._acceleration.begin(), data.aliveCount(), float4{0.f});
        }

        const float3& gravity = sceneState.physicsSettings()._gravity;
        for (const std::shared_ptr<ParticleUpdater>& up : _updaters)
        {
            up->update(deltaTimeUS, data, gravity);
        }

        const U32 aliveCount = data.aliveCount();
        renderState().drawState(aliveCount > 0u);
        if (aliveCount == 0u)
        {
            if (beforeEmission > 0u)
            {
                const float3& worldPosition = transform->getWorldPosition();
                setBounds(BoundingBox{worldPosition, worldPosition});
            }
        }
        else
        {
            BoundingBox aabb{};
            aabb.reset();
            const bool streaks = _appliedSettings._velocityShutter > 0.f && !data._velocity.empty();
            _velocityRange = 0.f;
            for (U32 i = 0u; i < aliveCount; ++i)
            {
                const float4& particle = data._position[i];
                F32 span = std::abs(particle.w);
                if (streaks)
                {
                    const float3 velocity = data._velocity[i].xyz;
                    _velocityRange = std::max({_velocityRange, std::abs(velocity.x), std::abs(velocity.y), std::abs(velocity.z)});
                    span += velocity.length() * _appliedSettings._velocityShutter;
                }
                // A flame's tips sway past its authored width and height
                const F32 radius = _appliedSettings._flameHeight > 0.f ? 1.1f * _appliedSettings._flameHeight + 0.8f * std::abs(particle.w)
                                                                       : _geometryRadius * span;
                const float3 extent{radius, radius, radius};
                aabb.add(particle.xyz - extent);
                aabb.add(particle.xyz + extent);
            }
            if (streaks)
            {
                // Packing moves each velocity component by up to half a byte step
                const F32 travel = 0.5f * std::sqrt(3.f) * _velocityRange / g_velocityByteRange * _appliedSettings._velocityShutter;
                const F32 margin = _geometryRadius * travel;
                const float3 extent{margin, margin, margin};
                aabb.set(aabb._min - extent, aabb._max + extent);
            }
            setBounds(aabb);
        }
    }
    else
    {
        renderState().drawState(false);
    }

    SceneNode::sceneUpdate(deltaTimeUS, sgn, sceneState);
}

U32 ParticleEmitter::getAliveParticleCount() const noexcept
{
    return _particles ? _particles->aliveCount() : 0u;
}

void ParticleEmitter::enableEmitter( const bool state ) noexcept
{
    if ( !state && !_sources.empty() )
    {
        _sources.front()->cancelQueuedBurst();
    }
    _enabled = state;
    renderState().drawState( state && getAliveParticleCount() > 0u );
}

bool ParticleEmitter::queueBurst( const U32 count ) noexcept
{
    if ( !_enabled || !_particles || _sources.empty() || count == 0u )
    {
        return false;
    }

    _sources.front()->queueBurst( count );
    return true;
}

void ParticleEmitter::addSource(const std::shared_ptr<ParticleSource>& source)
{
    if (source &&
        (!_particles || _particles->hasChannels(source->requiredChannels())) &&
        source->attach())
    {
        _sources.push_back(source);
    }
}

void ParticleEmitter::addUpdater(const std::shared_ptr<ParticleUpdater>& updater)
{
    if (updater && (!_particles || _particles->hasChannels(updater->requiredChannels())))
    {
        _updaters.push_back(updater);
    }
}

U64 ParticleEmitter::emittedCount() const noexcept
{
    U64 count = 0u;
    for (const auto& source : _sources)
    {
        count += source->emittedCount();
    }
    return count;
}

U64 ParticleEmitter::droppedCount() const noexcept
{
    U64 count = 0u;
    for (const auto& source : _sources)
    {
        count += source->droppedCount();
    }
    return count;
}

}
