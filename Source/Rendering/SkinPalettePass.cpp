// Copyright (c) 2026 DIVIDE-Studio

#include "Headers/SkinPalettePass.h"

#include "Core/Headers/HighWaterCapacity.h"
#include "Core/Headers/StringHelper.h"
#include "Core/Resources/Headers/ResourceCache.h"
#include "Geometry/Animations/Headers/SceneAnimator.h"
#include "Platform/Video/Headers/CommandBuffer.h"
#include "Platform/Video/Headers/Commands.h"
#include "Platform/Video/Headers/GFXDevice.h"
#include "Platform/Video/Headers/Pipeline.h"
#include "Platform/Video/Shaders/Headers/ShaderProgram.h"

namespace Divide
{
    namespace
    {
        /// Buffers that nothing has used for this long are released
        constexpr U64 MAX_UNUSED_FRAMES = 600u;

        // The names and sizes below match buildSkinPalettes.glsl
        constexpr U32 NO_WORD              = U32_MAX;
        constexpr size_t WORDS_PER_JOB     = 4u;
        constexpr size_t WORDS_PER_SOURCE  = 5u;
        constexpr size_t WORDS_PER_JOINT   = 10u;
        constexpr size_t WORDS_PER_INVERSE = 12u;
        constexpr size_t WORDS_PER_VALUE   = sizeof( float4 ) / sizeof( U32 );

        [[nodiscard]] U32 ToWord( const F32 value ) noexcept
        {
            return std::bit_cast<U32>( value );
        }

        void AppendPose( const std::span<const Animation::JointTransform> pose, vector<U32>& wordsInOut )
        {
            for ( const Animation::JointTransform& joint : pose )
            {
                const float4& rotation = joint._rotation._elements;
                for ( const F32 value : { rotation.x, rotation.y, rotation.z, rotation.w,
                                          joint._translation.x, joint._translation.y, joint._translation.z,
                                          joint._scale.x, joint._scale.y, joint._scale.z } )
                {
                    wordsInOut.push_back( ToWord( value ) );
                }
            }
        }

        [[nodiscard]] size_t PoseDataWordCount( const SceneAnimator& animator ) noexcept
        {
            const Animation::Skeleton& skeleton = animator.skeleton();
            size_t sampleCount = 1u;
            for ( const Animation::AnimationClip& clip : animator.clips() )
            {
                sampleCount += clip.sampleCount();
            }
            return skeleton.jointCount() + skeleton.paletteSize() * (1u + WORDS_PER_INVERSE) + sampleCount * skeleton.jointCount() * WORDS_PER_JOINT;
        }
    } // namespace

    SkinPalettePass::SkinPalettePass( GFXDevice& context )
        : _context( context )
    {
        ShaderModuleDescriptor compModule = {};
        compModule._moduleType = ShaderType::COMPUTE;
        compModule._sourceFile = "buildSkinPalettes.glsl";
        compModule._defines.emplace_back( Util::StringFormat( "WORK_GROUP_SIZE {}", Config::SkinPalettes::GROUP_SIZE ) );
        compModule._defines.emplace_back( Util::StringFormat( "MAX_JOINTS {}", Config::SkinPalettes::MAX_JOINTS ) );

        ShaderProgramDescriptor shaderDescriptor = {};
        shaderDescriptor._modules.push_back( compModule );
        _program = CreateResource( ResourceDescriptor<ShaderProgram>( "BuildSkinPalettes", shaderDescriptor ) );

        PipelineDescriptor pipelineDescriptor = {};
        pipelineDescriptor._shaderProgramHandle = _program;
        pipelineDescriptor._primitiveTopology   = PrimitiveTopology::COMPUTE;
        _pipeline = _context.newPipeline( pipelineDescriptor );

        createPaletteBuffer( HighWaterCapacity( 0u, 1u ) );
    }

    SkinPalettePass::~SkinPalettePass()
    {
        DestroyResource( _program );
    }

    void SkinPalettePass::prepare( Animation::SkinPaletteTable& tableInOut )
    {
        PROFILE_SCOPE_AUTO( Profiler::Category::Graphics );

        _frame = GFXDevice::FrameCount();
        _dispatches.clear();
        _uploadLock = {};
        _jobLock    = {};

        const ShaderProgram* const program = Get( _program );
        if ( program == nullptr || program->getState() != ResourceState::RES_LOADED )
        {
            upload( tableInOut );
            return;
        }
        _uploadBuffer.reset();

        const size_t capacity = std::min( HighWaterCapacity( _capacity, tableInOut.valueCount() ), Animation::SkinPaletteTable::MAX_VALUE_COUNT );
        if ( capacity != _capacity )
        {
            createPaletteBuffer( capacity );
        }

        const U32 lastBase = std::exchange( _currentBase, _currentBase == 0u ? to_U32( _capacity ) : 0u );
        _previousBase      = std::exchange( _hasPalettes, true ) ? lastBase : Animation::SkinPaletteTable::INVALID_OFFSET;

        if ( !tableInOut.jobs().empty() )
        {
            sortJobs( tableInOut );
            writeJobs( tableInOut );
        }
        releaseUnusedPoseData();
    }

    void SkinPalettePass::upload( Animation::SkinPaletteTable& tableInOut )
    {
        const std::span<const float4> palettes = tableInOut.buildAll();

        const size_t current  = _uploadBuffer != nullptr ? _uploadBuffer->getPrimitiveCount() : 0u;
        const size_t capacity = HighWaterCapacity( current, std::max( palettes.size(), size_t{ 1u } ) );
        if ( capacity != current )
        {
            ShaderBufferDescriptor bufferDescriptor = {};
            bufferDescriptor._updateFrequency  = BufferUpdateFrequency::OFTEN;
            bufferDescriptor._usageType        = BufferUsageType::UNBOUND_BUFFER;
            bufferDescriptor._ringBufferLength = Config::MAX_FRAMES_IN_FLIGHT + 1u;
            bufferDescriptor._elementCount     = to_U32( capacity );
            bufferDescriptor._elementSize      = sizeof( float4 );
            bufferDescriptor._name             = "SKIN_PALETTES_UPLOAD";
            _uploadBuffer = _context.newShaderBuffer( bufferDescriptor );
        }

        _hasPalettes  = false;
        _currentBase  = 0u;
        _previousBase = Animation::SkinPaletteTable::INVALID_OFFSET;
        if ( !palettes.empty() )
        {
            _uploadBuffer->incQueue();
            // writeData takes a mutable pointer but only reads from it
            _uploadLock = _uploadBuffer->writeData( { 0u, palettes.size() }, const_cast<float4*>( palettes.data() ) );
        }
    }

    void SkinPalettePass::createPaletteBuffer( const size_t capacity )
    {
        ShaderBufferDescriptor bufferDescriptor = {};
        bufferDescriptor._updateFrequency  = BufferUpdateFrequency::ONCE;
        bufferDescriptor._usageType        = BufferUsageType::UNBOUND_BUFFER;
        bufferDescriptor._ringBufferLength = 1u;
        bufferDescriptor._elementCount     = to_U32( capacity * 2u );
        bufferDescriptor._elementSize      = sizeof( float4 );
        bufferDescriptor._name             = "SKIN_PALETTES";
        _paletteBuffer = _context.newShaderBuffer( bufferDescriptor );
        _capacity      = capacity;
        _currentBase   = 0u;
        _hasPalettes   = false;
    }

    void SkinPalettePass::sortJobs( const Animation::SkinPaletteTable& table )
    {
        _sortedJobs.clear();
        const std::span<const Animation::SkinPaletteTable::Job> jobs = table.jobs();
        for ( U32 i = 0u; i < to_U32( jobs.size() ); ++i )
        {
            _sortedJobs.push_back( { ._poseData = jobs[i]._layerCount > 0u ? findPoseData( *jobs[i]._animator ) : nullptr, ._index = i } );
        }
        // One dispatch covers all jobs with the same pose data
        std::ranges::sort( _sortedJobs, []( const SortedJob& a, const SortedJob& b )
        {
            return a._poseData != b._poseData ? std::less<const PoseData*>{}( a._poseData, b._poseData ) : a._index < b._index;
        } );
    }

    void SkinPalettePass::writeJobs( Animation::SkinPaletteTable& tableInOut )
    {
        const std::span<const Animation::SkinPaletteTable::Job> jobs = tableInOut.jobs();

        // All the headers come first, so that the shader can find the one of its workgroup
        _jobWords.clear();
        _jobWords.resize( jobs.size() * WORDS_PER_JOB );
        for ( U32 i = 0u; i < to_U32( _sortedJobs.size() ); ++i )
        {
            const SortedJob& sorted                     = _sortedJobs[i];
            const Animation::SkinPaletteTable::Job& job = jobs[sorted._index];
            const U32 firstWord                         = to_U32( _jobWords.size() );
            U32 sourceCount                             = 0u;
            if ( sorted._poseData != nullptr )
            {
                writeLayers( *job._animator, *sorted._poseData, tableInOut.layers().subspan( job._firstLayer, job._layerCount ) );
                sourceCount = job._layerCount * 2u;
            }
            else
            {
                _builtPalette.resize( job._valueCount );
                tableInOut.build( job, _builtPalette );
                _jobWords.resize( firstWord + job._valueCount * WORDS_PER_VALUE );
                std::memcpy( _jobWords.data() + firstWord, _builtPalette.data(), job._valueCount * sizeof( float4 ) );
            }

            U32* const header = _jobWords.data() + i * WORDS_PER_JOB;
            header[0] = _currentBase + job._offset;
            header[1] = firstWord;
            header[2] = sourceCount;
            header[3] = job._valueCount;

            if ( i == 0u || _sortedJobs[i - 1u]._poseData != sorted._poseData )
            {
                const Animation::Skeleton& skeleton = job._animator->skeleton();
                _dispatches.push_back
                ( {
                    ._poseData           = sorted._poseData != nullptr ? sorted._poseData->_buffer.get() : nullptr,
                    ._firstJob           = i,
                    ._jointCount         = sorted._poseData != nullptr ? to_U32( skeleton.jointCount() ) : 0u,
                    ._paletteSize        = sorted._poseData != nullptr ? to_U32( skeleton.paletteSize() ) : 0u,
                    ._useDualQuaternions = job._animator->useDualQuaternion()
                } );
            }
            ++_dispatches.back()._jobCount;
        }

        const size_t current  = _jobBuffer != nullptr ? _jobBuffer->getPrimitiveCount() : 0u;
        const size_t capacity = HighWaterCapacity( current, _jobWords.size() );
        if ( capacity != current )
        {
            ShaderBufferDescriptor bufferDescriptor = {};
            bufferDescriptor._updateFrequency  = BufferUpdateFrequency::OFTEN;
            bufferDescriptor._usageType        = BufferUsageType::UNBOUND_BUFFER;
            bufferDescriptor._ringBufferLength = Config::MAX_FRAMES_IN_FLIGHT + 1u;
            bufferDescriptor._elementCount     = to_U32( capacity );
            bufferDescriptor._elementSize      = sizeof( U32 );
            bufferDescriptor._name             = "SKIN_PALETTE_JOBS";
            _jobBuffer = _context.newShaderBuffer( bufferDescriptor );
        }
        _jobBuffer->incQueue();
        _jobLock = _jobBuffer->writeData( { 0u, _jobWords.size() }, _jobWords.data() );
    }

    void SkinPalettePass::writeLayers( const SceneAnimator& animator, const PoseData& poseData, const std::span<const Animation::PoseLayer> layers )
    {
        size_t word = _jobWords.size();
        _jobWords.resize( word + layers.size() * 2u * WORDS_PER_SOURCE );
        for ( const Animation::PoseLayer& layer : layers )
        {
            for ( const Animation::PoseSource* const source : { &layer._current, &layer._previous } )
            {
                U32 firstSample = 0u;
                U32 maskWord    = NO_WORD;
                if ( source->_clip != nullptr )
                {
                    firstSample = poseData._firstSamples[to_size( source->_clip - animator.clips().data() )];
                }
                if ( !source->_jointWeights.empty() )
                {
                    maskWord = to_U32( _jobWords.size() );
                    std::ranges::transform( source->_jointWeights, std::back_inserter( _jobWords ), ToWord );
                }

                _jobWords[word]      = firstSample + source->_cursor._from;
                _jobWords[word + 1u] = firstSample + source->_cursor._to;
                _jobWords[word + 2u] = ToWord( source->_cursor._weight );
                _jobWords[word + 3u] = ToWord( source->_clip != nullptr ? source->_weight : 0.f );
                _jobWords[word + 4u] = maskWord;
                word += WORDS_PER_SOURCE;
            }
        }
    }

    const SkinPalettePass::PoseData* SkinPalettePass::findPoseData( const SceneAnimator& animator )
    {
        const auto [it, isNew] = _poseData.try_emplace( animator.poseSourceID() );
        if ( isNew )
        {
            createPoseData( animator, it->second );
        }
        it->second._lastUsedFrame = _frame;
        return it->second._buffer != nullptr ? &it->second : nullptr;
    }

    void SkinPalettePass::createPoseData( const SceneAnimator& animator, PoseData& dataOut )
    {
        const Animation::Skeleton& skeleton = animator.skeleton();
        const size_t wordCount              = PoseDataWordCount( animator );
        if ( skeleton.jointCount() > Config::SkinPalettes::MAX_JOINTS || wordCount * sizeof( U32 ) > GFXDevice::GetDeviceInformation()._maxSizeBytesSSBO )
        {
            // Once per animator while its poses are in use, because the result is remembered
            Console::warnfn( "Skin palettes: a skeleton with {} joints and {} words of pose data is too large for the GPU, so the main thread evaluates its poses",
                             skeleton.jointCount(), wordCount );
            return;
        }

        vector<U32> words;
        words.reserve( wordCount );
        for ( const std::span<const Animation::JointIndex> joints : { skeleton.parents(), skeleton.paletteJoints() } )
        {
            for ( const Animation::JointIndex joint : joints )
            {
                words.push_back( joint == Animation::INVALID_JOINT ? NO_WORD : to_U32( joint ) );
            }
        }
        for ( const mat4<F32>& inverseBind : skeleton.inverseBind() )
        {
            // The shader multiplies column vectors, so it needs the engine's columns
            for ( U8 column = 0u; column < 3u; ++column )
            {
                for ( U8 row = 0u; row < 4u; ++row )
                {
                    words.push_back( ToWord( inverseBind.m[row][column] ) );
                }
            }
        }
        // The bind pose counts as the first sample
        AppendPose( skeleton.bindPose(), words );
        U32 firstSample = 1u;
        for ( const Animation::AnimationClip& clip : animator.clips() )
        {
            dataOut._firstSamples.push_back( firstSample );
            AppendPose( clip.samples(), words );
            firstSample += clip.sampleCount();
        }
        DIVIDE_ASSERT( words.size() == wordCount );

        ShaderBufferDescriptor bufferDescriptor = {};
        bufferDescriptor._updateFrequency  = BufferUpdateFrequency::ONCE;
        bufferDescriptor._usageType        = BufferUsageType::UNBOUND_BUFFER;
        bufferDescriptor._ringBufferLength = 1u;
        bufferDescriptor._elementCount     = to_U32( ShaderBuffer::PaddedStorageCount( words.size(), sizeof( U32 ) ) );
        bufferDescriptor._elementSize      = sizeof( U32 );
        bufferDescriptor._initialData      = { words.data(), words.size() * sizeof( U32 ) };
        bufferDescriptor._name             = Util::StringFormat( "SKIN_POSE_DATA_{}", animator.poseSourceID() );
        dataOut._buffer = _context.newShaderBuffer( bufferDescriptor );
    }

    void SkinPalettePass::releaseUnusedPoseData()
    {
        if ( _frame % MAX_UNUSED_FRAMES != 0u )
        {
            return;
        }

        for ( auto it = _poseData.begin(); it != _poseData.end(); )
        {
            it = _frame - it->second._lastUsedFrame > MAX_UNUSED_FRAMES ? _poseData.erase( it ) : eastl::next( it );
        }
    }

    void SkinPalettePass::record( GFX::CommandBuffer& bufferInOut, GFX::MemoryBarrierCommand& memCmdInOut )
    {
        if ( _uploadLock._buffer != nullptr )
        {
            memCmdInOut._bufferLocks.push_back( _uploadLock );
        }
        if ( _dispatches.empty() )
        {
            return;
        }

        PROFILE_SCOPE_AUTO( Profiler::Category::Graphics );

        GFX::EnqueueCommand<GFX::BeginDebugScopeCommand>( bufferInOut )->_scopeName = "Build Skin Palettes";

        // The last frame may still read the half that is replaced here
        auto beforeBuilding = GFX::EnqueueCommand<GFX::MemoryBarrierCommand>( bufferInOut );
        for ( const BufferSyncUsage usage : { BufferSyncUsage::GPU_READ_TO_GPU_WRITE, BufferSyncUsage::GPU_WRITE_TO_GPU_WRITE } )
        {
            beforeBuilding->_bufferLocks.emplace_back( BufferLock{ ._range = { 0u, U32_MAX }, ._type = usage, ._buffer = _paletteBuffer->getBufferImpl() } );
        }

        GFX::EnqueueCommand<GFX::BindPipelineCommand>( bufferInOut )->_pipeline = _pipeline;
        const U32 maxGroupCount = std::max( to_U32( GFXDevice::GetDeviceInformation()._maxWorkgroupCount[0] ), 1u );
        for ( const Dispatch& dispatch : _dispatches )
        {
            {
                auto cmd = GFX::EnqueueCommand<GFX::BindShaderResourcesCommand>( bufferInOut );
                Set( AddBinding( *cmd, PerBatchSlot::SKIN_PALETTES, ShaderStageVisibility::COMPUTE_AND_GEOMETRY )._data, _paletteBuffer.get() );
                // Palettes that are only copied need no pose data, but the slot has to hold a buffer
                Set( AddBinding( *cmd, PerBatchSlot::SKIN_SOURCE_DATA, ShaderStageVisibility::COMPUTE )._data, dispatch._poseData != nullptr ? dispatch._poseData : _jobBuffer.get() );
            }
            {
                auto cmd = GFX::EnqueueCommand<GFX::BindShaderResourcesCommand>( bufferInOut );
                Set( AddBinding( *cmd, PerDrawSlot::SSBO_0, ShaderStageVisibility::COMPUTE )._data, _jobBuffer.get() );
            }

            for ( U32 done = 0u; done < dispatch._jobCount; )
            {
                const U32 groupCount = std::min( dispatch._jobCount - done, maxGroupCount );

                PushConstantsStruct& pushConstants = GFX::EnqueueCommand<GFX::SendPushConstantsCommand>( bufferInOut )->_fastData;
                pushConstants.data[0]         = MAT4_ZERO;
                pushConstants.data[0].m[0][0] = to_F32( dispatch._firstJob + done );
                pushConstants.data[0].m[0][1] = to_F32( dispatch._jointCount );
                pushConstants.data[0].m[0][2] = to_F32( dispatch._paletteSize );
                pushConstants.data[0].m[0][3] = dispatch._useDualQuaternions ? 1.f : 0.f;

                GFX::EnqueueCommand<GFX::DispatchShaderTaskCommand>( bufferInOut )->_workGroupSize = { groupCount, 1u, 1u };
                done += groupCount;
            }
        }

        GFX::EnqueueCommand<GFX::MemoryBarrierCommand>( bufferInOut )->_bufferLocks.emplace_back( BufferLock
        {
            ._range  = { 0u, U32_MAX },
            ._type   = BufferSyncUsage::GPU_WRITE_TO_GPU_READ,
            ._buffer = _paletteBuffer->getBufferImpl()
        } );
        GFX::EnqueueCommand<GFX::EndDebugScopeCommand>( bufferInOut );

        memCmdInOut._bufferLocks.push_back( _jobLock );
        _dispatches.clear();
    }

} // namespace Divide
