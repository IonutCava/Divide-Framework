// Copyright (c) 2026 DIVIDE-Studio

#include "Headers/SkinnedVertexPool.h"

#include "Core/Headers/HighWaterCapacity.h"
#include "Core/Headers/StringHelper.h"
#include "Core/Resources/Headers/ResourceCache.h"
#include "ECS/Components/Headers/AnimationComponent.h"
#include "Geometry/Animations/Headers/SceneAnimator.h"
#include "Geometry/Shapes/Headers/Object3D.h"
#include "Graphs/Headers/SceneGraphNode.h"
#include "Platform/Video/Buffers/VertexBuffer/Headers/VertexBuffer.h"
#include "Platform/Video/Headers/CommandBuffer.h"
#include "Platform/Video/Headers/Commands.h"
#include "Platform/Video/Headers/GFXDevice.h"
#include "Platform/Video/Headers/Pipeline.h"
#include "Platform/Video/Shaders/Headers/ShaderProgram.h"

namespace Divide
{
    namespace
    {
        /// Three for the position and one for the normal and tangent (skinnedVertices.cmn)
        constexpr U32 WORDS_PER_VERTEX = 4u;
        constexpr size_t BYTES_PER_VERTEX = WORDS_PER_VERTEX * sizeof( U32 );
        /// Positions in the pool reach the shader as floats, which hold every whole number up to this one
        constexpr size_t MAX_VERTEX_CAPACITY = size_t{ 1u } << 24u;
        /// Buffers that nothing has used for this long are released
        constexpr U64 MAX_UNUSED_FRAMES = 600u;

        /// Matches SOURCE_VERTEX_SIZE in skinVertices.glsl
        struct SourceVertex
        {
            float3   _position{};
            F32      _normal{ 0.f };
            F32      _tangent{ 0.f };
            vec4<U8> _weights{ 0u };
            vec4<U8> _indices{ 0u };
        };
        static_assert( sizeof( SourceVertex ) == 7u * sizeof( U32 ) );

        /// Smallest element count that is at least `count` and that every device accepts as the size of a storage buffer
        [[nodiscard]] size_t PaddedElementCount( const size_t count, const size_t elementSize )
        {
            // Both sizes are powers of two
            const size_t alignment = ShaderBuffer::AlignmentRequirement( BufferUsageType::UNBOUND_BUFFER );
            return Util::GetAlignmentCorrected( count, std::max( alignment, elementSize ) / elementSize );
        }

        [[nodiscard]] constexpr size_t GroupCount( const size_t vertexCount ) noexcept
        {
            return (vertexCount + Config::SkinnedVertices::GROUP_SIZE - 1u) / Config::SkinnedVertices::GROUP_SIZE;
        }

        /// The mesh that a component draws, or null if it cannot be skinned ahead of the draws
        [[nodiscard]] const VertexBuffer* SkinnableMesh( const AnimationComponent& component )
        {
            SceneGraphNode* const node = component.parentSGN();
            if ( node == nullptr || !Is3DObject( node->getNode().type() ) )
            {
                return nullptr;
            }

            Object3D& object = node->getNode<Object3D>();
            const VertexBuffer* const mesh = object.hasGeometryBuffer() ? object.geometryBuffer() : nullptr;
            // The pool copies each source once. A dynamic buffer can change without changing its identity.
            return mesh != nullptr && !mesh->allowsDynamicUpdates() && !mesh->getVertices().empty() &&
                   GroupCount( mesh->getVertexCount() ) <= GFXDevice::GetDeviceInformation()._maxWorkgroupCount[0]
                       ? mesh
                       : nullptr;
        }
    } // namespace

    SkinnedVertexPool::SkinnedVertexPool( GFXDevice& context )
        : _context( context )
    {
        for ( const bool useDualQuaternions : { false, true } )
        {
            ShaderModuleDescriptor compModule = {};
            compModule._moduleType = ShaderType::COMPUTE;
            compModule._sourceFile = "skinVertices.glsl";
            compModule._defines.emplace_back( Util::StringFormat( "WORK_GROUP_SIZE {}", Config::SkinnedVertices::GROUP_SIZE ) );
            compModule._defines.emplace_back( useDualQuaternions ? "USE_DUAL_QUAT_SKINNING" : "USE_MATRIX_SKINNING" );

            ShaderProgramDescriptor shaderDescriptor = {};
            shaderDescriptor._modules.push_back( compModule );

            const size_t index = useDualQuaternions ? 1u : 0u;
            _programs[index] = CreateResource( ResourceDescriptor<ShaderProgram>( useDualQuaternions ? "SkinVerticesDualQuat" : "SkinVerticesMatrix", shaderDescriptor ) );

            PipelineDescriptor pipelineDescriptor = {};
            pipelineDescriptor._shaderProgramHandle = _programs[index];
            pipelineDescriptor._primitiveTopology   = PrimitiveTopology::COMPUTE;
            _pipelines[index] = _context.newPipeline( pipelineDescriptor );
        }

        resize( 0u );
    }

    SkinnedVertexPool::~SkinnedVertexPool()
    {
        for ( Handle<ShaderProgram>& program : _programs )
        {
            DestroyResource( program );
        }
    }

    void SkinnedVertexPool::prepare( const std::span<AnimationComponent* const> components, const size_t maxBytes )
    {
        PROFILE_SCOPE_AUTO( Profiler::Category::Graphics );

        _frame = GFXDevice::FrameCount();

        // Without its shaders the pool would hand out blocks that nothing fills
        const bool canSkin = std::ranges::all_of( _programs, []( const Handle<ShaderProgram> handle )
        {
            const ShaderProgram* const program = Get( handle );
            return program != nullptr && program->getState() == ResourceState::RES_LOADED;
        } );

        const size_t maxBufferBytes = GFXDevice::GetDeviceInformation()._maxSizeBytesSSBO;
        const size_t usableBytes    = canSkin ? std::min( maxBytes, maxBufferBytes ) : 0u;
        const U32 maxCapacity       = to_U32( std::min( usableBytes / BYTES_PER_VERTEX, MAX_VERTEX_CAPACITY ) );
        if ( _cache.capacity() > maxCapacity )
        {
            resize( maxCapacity );
        }

        placeComponents( components );
        const size_t demand = to_size( _cache.demand() + _previousPoseDemand );
        if ( demand > _cache.capacity() && _cache.capacity() < maxCapacity )
        {
            resize( to_U32( std::min( HighWaterCapacity( _cache.capacity(), demand ), to_size( maxCapacity ) ) ) );
            // A new buffer is empty
            placeComponents( components );
        }

        if ( _cache.demand() > 0u )
        {
            _lastUsedFrame = _frame;
        }
        else if ( _cache.capacity() > 0u && _frame - _lastUsedFrame > MAX_UNUSED_FRAMES )
        {
            resize( 0u );
        }

        uploadJobs();
        releaseUnusedMeshSources();
    }

    void SkinnedVertexPool::placeComponents( const std::span<AnimationComponent* const> components )
    {
        _cache.beginFrame();
        _pendingJobs.clear();
        _previousPoseDemand = 0u;

        for ( AnimationComponent* const component : components )
        {
            component->skinnedVertexBase( Animation::SkinnedVertexCache::INVALID_BASE );
            component->previousSkinnedVertexBase( Animation::SkinnedVertexCache::INVALID_BASE );

            // A character that comes into view is skinned by the vertex shader in its first frame, so hidden ones cost nothing
            if ( component->animator() == nullptr || !component->pose().valid() || component->lastDrawnFrame() + 1u < _frame )
            {
                continue;
            }

            const VertexBuffer* const mesh = SkinnableMesh( *component );
            if ( mesh == nullptr )
            {
                continue;
            }

            const U32 vertexCount            = to_U32( mesh->getVertexCount() );
            const auto [base, needsSkinning] = _cache.acquire( component->pose(), to_U64( mesh->getGUID() ), vertexCount );
            component->skinnedVertexBase( base );
            if ( needsSkinning )
            {
                if ( component->previousPose().valid() && component->previousPose() != component->pose() )
                {
                    _previousPoseDemand += vertexCount;
                }
                _pendingJobs.push_back
                ( {
                    ._mesh               = mesh,
                    ._job                = { ._paletteOffset = component->skinPaletteOffset(), ._vertexBase = base },
                    ._useDualQuaternions = component->animator()->useDualQuaternion()
                } );
            }
        }

        // Only once every current pose has its place, because keeping a previous pose takes room from them
        for ( AnimationComponent* const component : components )
        {
            const U32 base = component->skinnedVertexBase();
            if ( base == Animation::SkinnedVertexCache::INVALID_BASE )
            {
                continue;
            }
            component->previousSkinnedVertexBase( component->previousPose() == component->pose()
                                                      ? base
                                                      : _cache.find( component->previousPose(), to_U64( SkinnableMesh( *component )->getGUID() ) ) );
        }
    }

    void SkinnedVertexPool::resize( const U32 vertexCapacity )
    {
        ShaderBufferDescriptor bufferDescriptor = {};
        bufferDescriptor._updateFrequency  = BufferUpdateFrequency::ONCE;
        bufferDescriptor._usageType        = BufferUsageType::UNBOUND_BUFFER;
        bufferDescriptor._ringBufferLength = 1u;
        // Whole vertices, because the shaders derive the start of the second stream from the length of the buffer
        bufferDescriptor._elementCount     = to_U32( PaddedElementCount( std::max( vertexCapacity, 1u ), BYTES_PER_VERTEX ) * WORDS_PER_VERTEX );
        bufferDescriptor._elementSize      = sizeof( U32 );
        bufferDescriptor._name             = "SKINNED_VERTICES";
        _vertexBuffer = _context.newShaderBuffer( bufferDescriptor );
        _cache.reset( vertexCapacity );
    }

    void SkinnedVertexPool::uploadJobs()
    {
        _jobs.clear();
        _jobLock = {};
        if ( _pendingJobs.empty() )
        {
            return;
        }

        // One dispatch covers all jobs with the same mesh
        std::ranges::sort( _pendingJobs, {}, []( const PendingJob& job ) { return job._mesh->getGUID(); } );
        for ( const PendingJob& pending : _pendingJobs )
        {
            _jobs.push_back( pending._job );

            MeshSource& source = _meshSources[pending._mesh->getGUID()];
            if ( source._buffer == nullptr )
            {
                createMeshSource( *pending._mesh, source );
            }
            source._lastUsedFrame = _frame;
        }

        const size_t current  = _jobBuffer != nullptr ? _jobBuffer->getPrimitiveCount() : 0u;
        const size_t capacity = HighWaterCapacity( current, _jobs.size() );
        if ( capacity != current )
        {
            ShaderBufferDescriptor bufferDescriptor = {};
            bufferDescriptor._updateFrequency  = BufferUpdateFrequency::OFTEN;
            bufferDescriptor._usageType        = BufferUsageType::UNBOUND_BUFFER;
            bufferDescriptor._ringBufferLength = Config::MAX_FRAMES_IN_FLIGHT + 1u;
            bufferDescriptor._elementCount     = to_U32( capacity );
            bufferDescriptor._elementSize      = sizeof( Job );
            bufferDescriptor._name             = "SKINNING_JOBS";
            _jobBuffer = _context.newShaderBuffer( bufferDescriptor );
        }
        _jobBuffer->incQueue();
        _jobLock = _jobBuffer->writeData( { 0u, _jobs.size() }, _jobs.data() );
    }

    void SkinnedVertexPool::createMeshSource( const VertexBuffer& mesh, MeshSource& sourceOut )
    {
        vector<SourceVertex> vertices;
        vertices.reserve( mesh.getVertexCount() );
        for ( const VertexBuffer::Vertex& vertex : mesh.getVertices() )
        {
            vertices.push_back
            ( {
                ._position = vertex._position,
                ._normal   = vertex._normal,
                ._tangent  = vertex._tangent,
                ._weights  = vertex._weights,
                ._indices  = vertex._indices
            } );
        }

        ShaderBufferDescriptor bufferDescriptor = {};
        bufferDescriptor._updateFrequency  = BufferUpdateFrequency::ONCE;
        bufferDescriptor._usageType        = BufferUsageType::UNBOUND_BUFFER;
        bufferDescriptor._ringBufferLength = 1u;
        bufferDescriptor._elementCount     = to_U32( PaddedElementCount( vertices.size() * (sizeof( SourceVertex ) / sizeof( U32 )), sizeof( U32 ) ) );
        bufferDescriptor._elementSize      = sizeof( U32 );
        bufferDescriptor._initialData      = { vertices.data(), vertices.size() * sizeof( SourceVertex ) };
        bufferDescriptor._name             = Util::StringFormat( "SKIN_SOURCE_{}", mesh.getGUID() );
        sourceOut._buffer = _context.newShaderBuffer( bufferDescriptor );
    }

    void SkinnedVertexPool::releaseUnusedMeshSources()
    {
        if ( _frame % MAX_UNUSED_FRAMES != 0u )
        {
            return;
        }

        for ( auto it = _meshSources.begin(); it != _meshSources.end(); )
        {
            it = _frame - it->second._lastUsedFrame > MAX_UNUSED_FRAMES ? _meshSources.erase( it ) : eastl::next( it );
        }
    }

    void SkinnedVertexPool::record( ShaderBuffer& skinPalettes, GFX::CommandBuffer& bufferInOut, GFX::MemoryBarrierCommand& memCmdInOut )
    {
        if ( _pendingJobs.empty() )
        {
            return;
        }

        PROFILE_SCOPE_AUTO( Profiler::Category::Graphics );

        GFX::EnqueueCommand<GFX::BeginDebugScopeCommand>( bufferInOut )->_scopeName = "Skin Vertices";

        // Earlier frames may still draw from the blocks that are replaced here
        auto beforeSkinning = GFX::EnqueueCommand<GFX::MemoryBarrierCommand>( bufferInOut );
        for ( const BufferSyncUsage usage : { BufferSyncUsage::GPU_READ_TO_GPU_WRITE, BufferSyncUsage::GPU_WRITE_TO_GPU_WRITE } )
        {
            beforeSkinning->_bufferLocks.emplace_back( BufferLock{ ._range = { 0u, U32_MAX }, ._type = usage, ._buffer = _vertexBuffer->getBufferImpl() } );
        }

        const size_t maxJobCount = std::max( to_size( GFXDevice::GetDeviceInformation()._maxWorkgroupCount[1] ), size_t{ 1u } );
        for ( size_t first = 0u; first < _pendingJobs.size(); )
        {
            const PendingJob& job = _pendingJobs[first];
            const auto last       = std::find_if( _pendingJobs.begin() + first, _pendingJobs.end(), [&job]( const PendingJob& other )
            {
                return other._mesh != job._mesh || other._useDualQuaternions != job._useDualQuaternions;
            } );
            const size_t jobCount = std::min( to_size( last - _pendingJobs.begin() ) - first, maxJobCount );
            const U32 vertexCount = to_U32( job._mesh->getVertexCount() );

            GFX::EnqueueCommand<GFX::BindPipelineCommand>( bufferInOut )->_pipeline = _pipelines[job._useDualQuaternions ? 1u : 0u];
            {
                auto cmd = GFX::EnqueueCommand<GFX::BindShaderResourcesCommand>( bufferInOut );
                Set( AddBinding( *cmd, PerBatchSlot::SKIN_PALETTES, ShaderStageVisibility::COMPUTE_AND_GEOMETRY )._data, &skinPalettes );
                Set( AddBinding( *cmd, PerBatchSlot::SKINNED_VERTICES, ShaderStageVisibility::COMPUTE_AND_GEOMETRY )._data, _vertexBuffer.get() );
                Set( AddBinding( *cmd, PerBatchSlot::SKIN_SOURCE_VERTICES, ShaderStageVisibility::COMPUTE )._data, _meshSources[job._mesh->getGUID()]._buffer.get() );
            }
            {
                auto cmd = GFX::EnqueueCommand<GFX::BindShaderResourcesCommand>( bufferInOut );
                Set( AddBinding( *cmd, PerDrawSlot::SSBO_0, ShaderStageVisibility::COMPUTE )._data, _jobBuffer.get() );
            }

            PushConstantsStruct& pushConstants = GFX::EnqueueCommand<GFX::SendPushConstantsCommand>( bufferInOut )->_fastData;
            pushConstants.data[0]         = MAT4_ZERO;
            pushConstants.data[0].m[0][0] = to_F32( first );
            pushConstants.data[0].m[0][1] = to_F32( vertexCount );

            GFX::EnqueueCommand<GFX::DispatchShaderTaskCommand>( bufferInOut )->_workGroupSize =
            {
                to_U32( GroupCount( vertexCount ) ),
                to_U32( jobCount ),
                1u
            };
            first += jobCount;
        }

        GFX::EnqueueCommand<GFX::MemoryBarrierCommand>( bufferInOut )->_bufferLocks.emplace_back( BufferLock
        {
            ._range  = { 0u, U32_MAX },
            ._type   = BufferSyncUsage::GPU_WRITE_TO_GPU_READ,
            ._buffer = _vertexBuffer->getBufferImpl()
        } );
        GFX::EnqueueCommand<GFX::EndDebugScopeCommand>( bufferInOut );

        memCmdInOut._bufferLocks.push_back( _jobLock );
        _pendingJobs.clear();
    }

} // namespace Divide
