// Copyright (c) 2026 DIVIDE-Studio

#include "Headers/VolumeGI.h"

#include "Core/Headers/Configuration.h"
#include "Core/Headers/PlatformContext.h"
#include "Core/Headers/TaskPool.h"
#include "Core/Resources/Headers/ResourceCache.h"
#include "Core/Time/Headers/ApplicationTimer.h"
#include "ECS/Components/Headers/EnvironmentProbeComponent.h"
#include "Graphs/Headers/SceneGraph.h"
#include "Graphs/Headers/SceneGraphNode.h"
#include "Platform/Video/Buffers/RenderTarget/Headers/RenderTarget.h"
#include "Platform/Video/Buffers/ShaderBuffer/Headers/ShaderBuffer.h"
#include "Platform/Video/Headers/GFXDevice.h"
#include "Platform/Video/Shaders/Headers/ShaderProgram.h"
#include "Rendering/Camera/Headers/CameraSnapshot.h"
#include "Rendering/Lighting/Headers/LightUploadState.h"
#include "Scenes/Headers/SceneEnvironmentProbePool.h"

namespace Divide
{
    using namespace Config::LightingVolumes;

    namespace
    {
        enum class Phase : U8 // As in giVolume.glsl
        {
            LAMPS = 0,
            PREPARE,
            PLAN,
            CAPTURE,
            CLEAR_SHADOWS,
            SHADOWS,
            RELIGHT
        };

        constexpr U32 OPTION_CAPTURING    = 1u; // As in giVolume.glsl
        constexpr U32 OPTION_NEW_GEOMETRY = 2u;
        constexpr U32 OPTION_NEW_SKY      = 4u;

        // GPU time a capturing step may take and its first budget in triangles visited, per quality. Measured on an RX 9070 XT.
        constexpr std::array<F32, to_base( GIQuality::COUNT )> TARGET_MS{ 0.f, 1.25f, 1.5f, 2.f };
        constexpr std::array<F32, to_base( GIQuality::COUNT )> FIRST_BUDGET{ 0.f, 2'000'000.f, 2'000'000.f, 3'666'666.f };

        constexpr U32 SKY_STEPS = 40u;            // Steps that follow a changed sky quickly
        constexpr U32 SETTLE_STEPS = 30u;         // Bounces to wait for before the first looks are shown
        constexpr F32 FADE_SECONDS = 0.5f;
        constexpr U64 SCAN_INTERVAL = 15u;        // Frames
        constexpr U64 EDITOR_SCAN_INTERVAL = 60u; // Frames. Material edits raise no event
        constexpr U16 MAX_WAITING_SCANS = 40u;
        constexpr F32 ACTIVE_BONUS = 10.f;        // Metres. Keeps two volumes at the limit from taking turns
        constexpr U32 LAST_EXACT_STEP = 1u << 23u; // Shaders receive steps as floats

        [[nodiscard]] constexpr U32 BlockElements( const LightingVolumeLayout& layout ) noexcept
        {
            return LightingVolumeBlock::Elements( layout.probeCount() );
        }

        /// Buffer sizes are whole multiples of the device's storage alignment.
        [[nodiscard]] U32 PaddedElements( const U32 count ) noexcept
        {
            const size_t alignment = ShaderBuffer::AlignmentRequirement( BufferUsageType::UNBOUND_BUFFER );
            return to_U32( Util::GetAlignmentCorrected( count * sizeof( uint4 ), alignment ) / sizeof( uint4 ) );
        }

        [[nodiscard]] U64 MaxProbeElements() noexcept
        {
            return GFXDevice::GetDeviceInformation()._maxSizeBytesSSBO / sizeof( uint4 );
        }

        void Barrier( GFX::CommandBuffer& bufferInOut, ShaderBuffer& buffer, const BufferSyncUsage usage )
        {
            GFX::EnqueueCommand<GFX::MemoryBarrierCommand>( bufferInOut )->_bufferLocks.emplace_back( BufferLock
            {
                ._range = { 0u, U32_MAX },
                ._type = usage,
                ._buffer = buffer.getBufferImpl()
            } );
        }

        void Timestamp( GFX::CommandBuffer& bufferInOut, const U32 update, const GFX::RegionPoint point )
        {
            auto timestamp = GFX::EnqueueCommand<GFX::RegionTimestampCommand>( bufferInOut );
            timestamp->_tag = update;
            timestamp->_point = point;
        }
    }

    bool VolumeGI::Placement::operator==( const Placement& other ) const noexcept
    {
        return _edgeFade == other._edgeFade &&
               _layout == other._layout &&
               _box.position() == other._box.position() &&
               _box.halfExtents() == other._box.halfExtents() &&
               _box.axis() == other._box.axis();
    }

    VolumeGI::VolumeGI( PlatformContext& context, std::atomic_uint& loadTasks )
        : PlatformContextComponent( context )
        , _pacer( TARGET_MS[to_base( ActiveGIQuality( context.config() ) )], FIRST_BUDGET[to_base( ActiveGIQuality( context.config() ) )] )
        , _quality( ActiveGIQuality( context.config() ) )
    {
        if ( _quality == GIQuality::OFF )
        {
            return;
        }

        const auto load = [&]( const std::string_view name, const ShaderProgramDescriptor& descriptor )
        {
            ResourceDescriptor<ShaderProgram> resource( name, descriptor );
            resource.waitForReady( false );
            return CreateResource( resource, loadTasks );
        };
        const auto loadCompute = [&]( const std::string_view name, const char* source, const U32 perPassMask, GFX::BindPipelineCommand& pipelineOut )
        {
            ShaderModuleDescriptor shaderModule{};
            shaderModule._moduleType = ShaderType::COMPUTE;
            shaderModule._sourceFile = source;
            ShaderProgramDescriptor program{};
            program._modules.push_back( shaderModule );
            const Handle<ShaderProgram> shader = load( name, program );

            PipelineDescriptor pipeline{};
            pipeline._shaderProgramHandle = shader;
            pipeline._primitiveTopology = PrimitiveTopology::COMPUTE;
            pipeline._perPassBindingMask = perPassMask;
            pipelineOut._pipeline = _context.gfx().newPipeline( pipeline );
            return shader;
        };

        constexpr U32 probesMask = 1u << to_base( PerPassSlot::GI_PROBES );
        _skyShader = loadCompute( "giSky", "giSky.glsl", probesMask, _skyPipeline );
        _updateShader = loadCompute( "giVolume", "giVolume.glsl",
                                     probesMask |
                                     ( 1u << to_base( PerPassSlot::LIGHT_SCENE ) ) |
                                     ( 1u << to_base( PerPassSlot::LIGHT_NORMAL ) ) |
                                     ( 1u << to_base( PerPassSlot::VISIBLE_INSTANCE_COUNTS ) ),
                                     _updatePipeline );

        if constexpr ( Config::Build::ENABLE_EDITOR )
        {
            for ( size_t i = 0u; i < _debugShaders.size(); ++i )
            {
                const bool world = i == 0u;
                ShaderProgramDescriptor program{};
                program._globalDefines.emplace_back( world ? "GI_DEBUG_WORLD" : "GI_DEBUG_PROBES" );
                for ( const ShaderType type : { ShaderType::VERTEX, ShaderType::FRAGMENT } )
                {
                    ShaderModuleDescriptor shaderModule{};
                    shaderModule._moduleType = type;
                    shaderModule._sourceFile = "giDebug.glsl";
                    program._modules.push_back( shaderModule );
                }
                _debugShaders[i] = load( world ? "giDebugWorld" : "giDebugProbes", program );

                PipelineDescriptor pipeline{};
                pipeline._shaderProgramHandle = _debugShaders[i];
                pipeline._primitiveTopology = PrimitiveTopology::TRIANGLES;
                pipeline._stateBlock._cullMode = CullMode::NONE;
                pipeline._perPassBindingMask = world ? 0u : probesMask;
                _debugPipelines[i]._pipeline = _context.gfx().newPipeline( pipeline );
            }
        }

        ShaderBufferDescriptor feedback{};
        feedback._name = "GI feedback";
        feedback._usageType = BufferUsageType::UNBOUND_BUFFER;
        feedback._updateFrequency = BufferUpdateFrequency::OCCASIONAL;
        feedback._hostVisible = true;
        feedback._asyncCompute = usesAsyncCompute();
        feedback._elementSize = sizeof( uint4 );
        feedback._elementCount = PaddedElements( FEEDBACK_RECORDS );
        feedback._initialData = { _feedback.front().data(), sizeof( _feedback.front() ) };
        _feedbackBuffer = _context.gfx().newShaderBuffer( feedback );

        createProbeBuffer( LightingVolumeBlock::SKY_ELEMENTS );
        _volumes.reserve( MAX_ACTIVE_VOLUMES );
    }

    VolumeGI::~VolumeGI()
    {
        for ( Volume& volume : _volumes )
        {
            if ( volume._job != nullptr )
            {
                volume._job->_cancelled.store( true, std::memory_order_relaxed );
            }
        }
        for ( Handle<ShaderProgram>& shader : _debugShaders )
        {
            DestroyResource( shader );
        }
        DestroyResource( _updateShader );
        DestroyResource( _skyShader );
    }

    void VolumeGI::Restart( Volume& volume ) noexcept
    {
        volume._step = 0u;
        volume._weight = 0.f;
        volume._firstLooksStep = U32_MAX;
        volume._captured = false;
        volume._reflected = false;
        volume._newGeometry = false;
        ++volume._epoch;
    }

    const VolumeGI::Volume* VolumeGI::findVolume( const I64 guid ) const noexcept
    {
        const auto it = std::ranges::find( _volumes, guid, &Volume::_guid );
        return it == _volumes.end() ? nullptr : &*it;
    }

    VolumeGI::Volume* VolumeGI::findVolume( const I64 guid ) noexcept
    {
        return const_cast<Volume*>( std::as_const( *this ).findVolume( guid ) );
    }

    VolumeGI::VolumeState VolumeGI::volumeState( const I64 guid ) const noexcept
    {
        if ( _quality == GIQuality::OFF )
        {
            return VolumeState::OFF;
        }
        const Volume* volume = findVolume( guid );
        if ( volume == nullptr )
        {
            return VolumeState::TOO_FAR;
        }
        if ( !volume->ready() )
        {
            return VolumeState::LOADING;
        }
        return volume->_captured && volume->_weight == 1.f ? VolumeState::READY : VolumeState::SETTLING;
    }

    void VolumeGI::update( const SceneEnvironmentProbePool& probes, const SceneGraph& graph, const float3& eye )
    {
        if ( _quality == GIQuality::OFF )
        {
            return;
        }
        PROFILE_SCOPE_AUTO( Profiler::Category::Graphics );

        collectResults();
        finishLastUpdate();
        if ( _graph != &graph )
        {
            for ( Volume& volume : _volumes )
            {
                if ( volume._job != nullptr )
                {
                    volume._job->_cancelled.store( true, std::memory_order_relaxed );
                }
            }
            _volumes.clear();
            _graph = &graph;
        }
        collectVolumes( probes, eye );
        refreshGeometry( graph );
        placeBlocks();
        fadeIn();
        planUpdate();
        writeRecords();
    }

    void VolumeGI::finishLastUpdate() noexcept
    {
        const Plan plan = std::exchange( _plan, {} );
        if ( plan._field == nullptr )
        {
            return;
        }
        if ( _pending.exchange( false ) )
        {
            // Nothing was drawn, so the same step runs again.
            _skyRevision = plan._updatesSky ? 0u : _skyRevision;
            return;
        }
        if ( plan._updatesSky )
        {
            for ( Volume& volume : _volumes )
            {
                volume._skySteps = SKY_STEPS;
            }
        }
        if ( Volume* volume = findVolume( plan._guid ); volume != nullptr )
        {
            volume->_step = plan._step + 1u < LAST_EXACT_STEP ? plan._step + 1u : LAST_EXACT_STEP / 2u + ( plan._step + 1u ) % 2u;
            volume->_newGeometry = false;
            volume->_skySteps -= std::min( volume->_skySteps, 1u );
        }
    }

    void VolumeGI::collectVolumes( const SceneEnvironmentProbePool& probes, const float3& eye )
    {
        _requests.clear();
        const bool recaptureReflections = std::exchange( _recaptureReflections, false );
        probes.lockProbeList();
        for ( EnvironmentProbeComponent* probe : probes.getLocked() )
        {
            const LightingVolumeSettings& settings = probe->settings();
            if ( recaptureReflections && settings.reflections() )
            {
                probe->dirty( true );
            }
            if ( !probe->enabled() || !settings.globalIllumination() || !probe->parentSGN()->hasFlag( SceneGraphNode::Flags::ACTIVE ) )
            {
                continue;
            }
            Request& request = _requests.emplace_back();
            request._guid = probe->getGUID();
            request._minimumLight = settings.minimumLight();
            request._placement._box = probe->box();
            request._placement._edgeFade = settings.edgeFade();
            request._placement._layout = LightingVolumeLayout::Create( probe->box().halfExtents() * 2.f, settings.probeSpacing(), settings.edgeFade() );
            request._distance = std::max( probe->box().distance( eye ), 0.f );
            request._priority = request._distance - ( findVolume( request._guid ) != nullptr ? ACTIVE_BONUS : 0.f );
        }
        probes.unlockProbeList();

        std::ranges::sort( _requests, {}, &Request::_priority );
        const U64 maxElements = MaxProbeElements();
        U64 elements = LightingVolumeBlock::SKY_ELEMENTS;
        U32 probeCount = 0u;
        size_t kept = 0u;
        for ( const Request& request : _requests )
        {
            const LightingVolumeLayout& layout = request._placement._layout;
            elements += BlockElements( layout );
            probeCount += layout.probeCount();
            if ( kept == MAX_ACTIVE_VOLUMES || probeCount > MAX_PROBES || elements > maxElements )
            {
                break;
            }
            ++kept;
        }
        if ( kept < _requests.size() )
        {
            if ( !_limitReported )
            {
                Console::warnfn( "Lighting volumes: only the {} nearest of {} are lit. The rest exceed the probe memory limit.", kept, _requests.size() );
                _limitReported = true;
            }
            _requests.resize( kept );
        }

        eastl::erase_if( _volumes, [this]( const Volume& volume )
        {
            const bool stays = std::ranges::find( _requests, volume._guid, &Request::_guid ) != _requests.end();
            if ( !stays && volume._job != nullptr )
            {
                volume._job->_cancelled.store( true, std::memory_order_relaxed );
            }
            return !stays;
        } );
        for ( const Request& request : _requests )
        {
            Volume* volume = findVolume( request._guid );
            if ( volume == nullptr )
            {
                volume = &_volumes.emplace_back();
                volume->_guid = request._guid;
            }
            volume->_wanted = request._placement;
            volume->_minimumLight = request._minimumLight;
            volume->_distance = request._distance;
        }
    }

    void VolumeGI::refreshGeometry( const SceneGraph& graph )
    {
        for ( Volume& volume : _volumes )
        {
            if ( volume._job != nullptr && volume._job->_done.load( std::memory_order_acquire ) )
            {
                adoptGeometry( volume );
            }
        }

        const U64 frame = GFXDevice::FrameCount();
        const U64 revision = graph.worldAORevision();
        for ( size_t i = 0u; i < _volumes.size(); ++i )
        {
            const size_t index = ( _scanCursor + i ) % _volumes.size();
            Volume& volume = _volumes[index];
            const U64 age = frame - volume._scanFrame;
            const bool changed = !volume._settled || volume._scannedRevision != revision || volume._scanned != volume._wanted;
            const bool periodic = Config::Build::ENABLE_EDITOR && age >= EDITOR_SCAN_INTERVAL;
            if ( age >= SCAN_INTERVAL && ( changed || periodic ) )
            {
                volume._scanFrame = frame;
                volume._scannedRevision = revision;
                scanGeometry( volume, graph );
                _scanCursor = index + 1u;
                break;
            }
        }
    }

    void VolumeGI::scanGeometry( Volume& volume, const SceneGraph& graph )
    {
        const VolumeGeometryState state = InspectVolumeGeometry( graph, volume._wanted._box );
        // Act on the second equal look, so that dragging a box or loading a scene does not start a rebuild every time.
        const bool placed = volume._scanned == volume._wanted;
        const bool still = placed && volume._scannedFingerprint == state._fingerprint;
        volume._scanned = volume._wanted;
        volume._scannedFingerprint = state._fingerprint;
        volume._waitingScans = placed && ( state._loading || !still ) ? std::min<U16>( volume._waitingScans + 1u, MAX_WAITING_SCANS ) : 0u;
        // A scene that never stops changing must not keep a volume dark. Once lit, it waits for the scene to rest.
        const bool overdue = volume._waitingScans == MAX_WAITING_SCANS && ( still || volume._field == nullptr );
        volume._settled = overdue || ( still && !state._loading );
        if ( !volume._settled )
        {
            return;
        }
        if ( volume._job != nullptr )
        {
            const bool current = volume._job->_fingerprint == state._fingerprint;
            if ( volume._job->_placement == volume._wanted && ( overdue || current ) )
            {
                volume._settled = current; // Look again after an outdated job
                return;
            }
            volume._job->_cancelled.store( true, std::memory_order_relaxed );
            volume._job.reset();
        }
        if ( volume._field != nullptr && volume._lit == volume._wanted && volume._fingerprint == state._fingerprint )
        {
            return;
        }

        auto job = std::make_shared<GeometryJob>();
        job->_placement = volume._wanted;
        job->_fingerprint = state._fingerprint;
        job->_source = CopyVolumeGeometry( graph, volume._wanted._box );
        volume._job = job;
        _context.taskPool( TaskPoolType::LOW_PRIORITY ).enqueue( *CreateTask( [job]( const Task& )
        {
            job->_geometry = SimplifyVolumeGeometry( job->_source, job->_cancelled );
            job->_source = {};
            job->_done.store( true, std::memory_order_release );
        } ) );
    }

    void VolumeGI::adoptGeometry( Volume& volume )
    {
        const std::shared_ptr<GeometryJob> job = std::exchange( volume._job, nullptr );
        const VolumeGeometry& geometry = job->_geometry;

        const size_t bytes = geometry._words.size() * sizeof( U32 );
        const size_t storage = Util::GetAlignmentCorrected( bytes, ShaderBuffer::AlignmentRequirement( BufferUsageType::UNBOUND_BUFFER ) );
        ShaderBufferDescriptor descriptor{};
        descriptor._name = "GI volume geometry";
        descriptor._usageType = BufferUsageType::UNBOUND_BUFFER;
        descriptor._updateFrequency = BufferUpdateFrequency::ONCE;
        descriptor._asyncCompute = usesAsyncCompute();
        descriptor._elementSize = sizeof( U32 );
        descriptor._elementCount = to_U32( storage / sizeof( U32 ) );
        descriptor._initialData = { const_cast<U32*>( geometry._words.data() ), bytes };
        volume._field = _context.gfx().newShaderBuffer( descriptor );
        _asyncFromFrame = GFXDevice::FrameCount() + 2u;

        volume._triangles = geometry._triangleCount;
        volume._fingerprint = job->_fingerprint;
        ++volume._geometryRevision;
        if ( volume._firstElement == NO_ELEMENT || volume._lit != job->_placement )
        {
            if ( volume._lit._layout.probeCount() != job->_placement._layout.probeCount() )
            {
                volume._firstElement = NO_ELEMENT;
            }
            volume._lit = job->_placement;
            Restart( volume );
        }
        else
        {
            // Probes keep their light until they have looked again.
            volume._newGeometry = true;
            volume._captured = false;
            ++volume._epoch;
        }
        Console::printfn( "Lighting volume: {} probes, {:.2f} m apart, see {} of {} triangles from {} surfaces and {} small lights",
                          volume.probeCount(), volume._lit._layout._spacing, geometry._triangleCount, geometry._sourceTriangleCount,
                          geometry._surfaceCount, geometry._emitterCount );
    }

    void VolumeGI::createProbeBuffer( const U32 elementCount )
    {
        ShaderBufferDescriptor descriptor{};
        descriptor._name = "GI probes";
        descriptor._usageType = BufferUsageType::UNBOUND_BUFFER;
        descriptor._updateFrequency = BufferUpdateFrequency::ONCE;
        descriptor._asyncCompute = usesAsyncCompute();
        descriptor._elementSize = sizeof( uint4 );
        descriptor._elementCount = PaddedElements( elementCount );
        _probeBuffer = _context.gfx().newShaderBuffer( descriptor );
        _skyRevision = 0u;
        _asyncFromFrame = GFXDevice::FrameCount() + 2u;
    }

    void VolumeGI::placeBlocks()
    {
        if ( _volumes.empty() )
        {
            if ( _probeBuffer->getPrimitiveCount() > PaddedElements( LightingVolumeBlock::SKY_ELEMENTS ) )
            {
                createProbeBuffer( LightingVolumeBlock::SKY_ELEMENTS );
            }
            return;
        }

        const auto place = [this]( Volume& volume )
        {
            fixed_vector<ElementBlock, MAX_ACTIVE_VOLUMES> used;
            for ( const Volume& other : _volumes )
            {
                if ( other._firstElement != NO_ELEMENT )
                {
                    used.push_back( { other._firstElement, BlockElements( other._lit._layout ) } );
                }
            }
            volume._firstElement = FindFreeElements( { used.data(), used.size() }, LightingVolumeBlock::SKY_ELEMENTS, _probeBuffer->getPrimitiveCount(), BlockElements( volume._lit._layout ) );
            return volume._firstElement != NO_ELEMENT;
        };
        const auto waits = []( const Volume& volume ) { return volume._field != nullptr && volume._firstElement == NO_ELEMENT; };

        for ( Volume& volume : _volumes )
        {
            if ( !waits( volume ) || place( volume ) )
            {
                continue;
            }
            // Make room for the volumes that are still loading too, because every probe starts again.
            const auto totalElements = [this]()
            {
                U32 elements = LightingVolumeBlock::SKY_ELEMENTS;
                for ( const Volume& other : _volumes )
                {
                    elements += std::max( BlockElements( other._wanted._layout ), other._field != nullptr ? BlockElements( other._lit._layout ) : 0u );
                }
                return elements;
            };
            // The limit counts boxes as authored now, so one that was just made smaller goes dark if its old probes do not fit
            const bool overLimit = totalElements() > MaxProbeElements();
            for ( Volume& other : _volumes )
            {
                if ( overLimit && BlockElements( other._lit._layout ) > BlockElements( other._wanted._layout ) )
                {
                    other._field.reset();
                }
                other._firstElement = NO_ELEMENT;
                Restart( other );
            }
            createProbeBuffer( totalElements() );
            for ( Volume& other : _volumes )
            {
                if ( waits( other ) && !place( other ) )
                {
                    DIVIDE_UNEXPECTED_CALL_MSG( "A new probe buffer must hold every volume" );
                }
            }
            return;
        }
    }

    void VolumeGI::fadeIn() noexcept
    {
        const D64 seconds = Time::App::ElapsedSeconds();
        _pacer.frame( to_F32( Time::SecondsToMilliseconds<D64>( seconds - _lastSeconds ) ) );
        const F32 step = to_F32( CLAMPED( seconds - _lastSeconds, 0., 0.1 ) ) / FADE_SECONDS;
        _lastSeconds = seconds;
        for ( Volume& volume : _volumes )
        {
            if ( volume._captured || ( volume._firstLooksStep != U32_MAX && volume._step >= volume._firstLooksStep + SETTLE_STEPS ) )
            {
                volume._weight = std::min( volume._weight + step, 1.f );
            }
            // Reflections captured until now show the lighting from before the volume was ready.
            if ( volume._captured && volume._weight == 1.f && !volume._reflected )
            {
                volume._reflected = true;
                _recaptureReflections = true;
            }
        }
    }

    void VolumeGI::planUpdate()
    {
        const U32 skyRevision = SceneEnvironmentProbePool::SkyLightRevision();
        // Without a finished sky light its table would hold nothing.
        if ( skyRevision == 0u )
        {
            return;
        }

        fixed_vector<VolumeCandidate, MAX_ACTIVE_VOLUMES> candidates;
        for ( Volume& volume : _volumes )
        {
            candidates.push_back( { ._distance = volume._distance, ._waited = volume._waited++, ._ready = volume.ready(), ._captured = volume._captured } );
        }
        const U64 frame = GFXDevice::FrameCount();
        const size_t picked = PickVolume( { candidates.data(), candidates.size() }, to_U32( frame ) );
        if ( picked == NO_VOLUME )
        {
            return;
        }

        Volume& volume = _volumes[picked];
        volume._waited = 0u;
        _updateCounter = ( _updateCounter + 1u ) % LAST_EXACT_STEP;

        _plan._field = volume._field.get();
        _plan._guid = volume._guid;
        _plan._update = _updateCounter;
        _plan._step = volume._step;
        _plan._triangles = volume._triangles;
        _plan._probes = volume.probeCount();
        _plan._capturing = !volume._captured;
        _plan._budget = _plan._capturing ? _pacer.begin( _updateCounter ) : 0.f;
        _plan._updatesSky = _skyRevision != skyRevision;
        _skyRevision = skyRevision;
        _plan._options = ( _plan._capturing ? OPTION_CAPTURING : 0u ) |
                         ( volume._newGeometry ? OPTION_NEW_GEOMETRY : 0u ) |
                         ( _plan._updatesSky || volume._skySteps > 0u ? OPTION_NEW_SKY : 0u );
        // The compute queue does not own the sky maps, and this step must see the new table.
        _plan._runsAsync = usesAsyncCompute() && !_plan._updatesSky && frame >= _asyncFromFrame;
        _pastUpdates[_updateCounter % _pastUpdates.size()] = { ._guid = volume._guid, ._update = _updateCounter, ._epoch = volume._epoch, ._step = volume._step };
        _pending.store( true );
    }

    void VolumeGI::writeRecords() noexcept
    {
        fixed_vector<const Volume*, MAX_ACTIVE_VOLUMES> sorted;
        for ( const Volume& volume : _volumes )
        {
            if ( volume.ready() )
            {
                sorted.push_back( &volume );
            }
        }
        const auto size = []( const Volume* volume )
        {
            const float3 half = volume->_lit._box.halfExtents();
            return half.x * half.y * half.z;
        };
        std::ranges::sort( sorted, {}, size );

        _recordCount = 0u;
        for ( const Volume* volume : sorted )
        {
            const OBB& box = volume->_lit._box;
            const auto& axis = box.axis();
            const U32 probes = volume->probeCount();
            const bool updates = _plan._field != nullptr && _plan._guid == volume->_guid;
            const U32 lastStep = volume->_step - std::min( volume->_step, 1u );
            const auto light = [volume, probes]( const U32 step )
            {
                return to_I32( volume->_firstElement + LightingVolumeBlock::Light( probes, step ) );
            };

            LightingVolumeRecord& record = _records[_recordCount];
            record._centre.set( box.position(), volume->_lit._layout._spacing );
            record._axisX.set( axis[0], volume->_lit._edgeFade );
            record._axisY.set( axis[1], volume->_minimumLight );
            record._axisZ.set( axis[2], volume->_weight );
            record._halfSize.set( box.halfExtents(), 0.f );
            record._cells.set( volume->_lit._layout._cells, to_I32( volume->_firstElement ) );
            record._offsets.set( light( updates ? volume->_step : lastStep ),
                                 to_I32( volume->_firstElement + LightingVolumeBlock::Captures( probes ) ),
                                 volume->_geometryRevision,
                                 0 );
            _previousLight[_recordCount] = light( lastStep );
            if ( updates )
            {
                _plan._volume = _recordCount;
            }
            ++_recordCount;
        }
    }

    U32 VolumeGI::volumesForStage( const RenderStage stage, const std::span<LightingVolumeRecord, MAX_ACTIVE_VOLUMES> recordsOut ) const noexcept
    {
        if ( stage == RenderStage::NODE_PREVIEW || stage == RenderStage::SHADOW )
        {
            return 0u;
        }
        std::copy_n( _records.begin(), _recordCount, recordsOut.begin() );
        if ( stage != RenderStage::DISPLAY )
        {
            // These passes run beside the update, so they read what the one before it left.
            for ( U32 i = 0u; i < _recordCount; ++i )
            {
                recordsOut[i]._offsets.x = _previousLight[i];
            }
        }
        return _recordCount;
    }

    void VolumeGI::record( const CameraSnapshot& cameraSnapshot, const LightDataBinding& lightData, GFX::CommandBuffer& bufferInOut )
    {
        if ( _quality == GIQuality::OFF || !_pending.exchange( false ) )
        {
            return;
        }
        PROFILE_SCOPE_AUTO( Profiler::Category::Graphics );

        const Plan& plan = _plan;
        const bool runsAsync = plan._runsAsync && lightData._lights->supportsPersistentWrites() && lightData._scene->supportsPersistentWrites();
        if ( runsAsync )
        {
            GFX::EnqueueCommand<GFX::BeginAsyncComputeCommand>( bufferInOut )->_scopeName = "Global Illumination";
        }
        else
        {
            Barrier( bufferInOut, *_probeBuffer, BufferSyncUsage::GPU_READ_TO_GPU_WRITE );
        }
        const auto barrier = [&]() { Barrier( bufferInOut, *_probeBuffer, BufferSyncUsage::GPU_WRITE_TO_GPU_WRITE ); };
        barrier();

        if ( plan._updatesSky )
        {
            GFX::EnqueueCommand<GFX::BeginDebugScopeCommand>( bufferInOut )->_scopeName = "GI Sky";
            GFX::EnqueueCommand( bufferInOut, _skyPipeline );
            const RTAttachment* sky = SceneEnvironmentProbePool::ReflectionTarget()._rt->getAttachment( RTAttachmentType::COLOUR );
            auto bindSky = GFX::EnqueueCommand<GFX::BindShaderResourcesCommand>( bufferInOut );
            bindSky->_usage = DescriptorSetUsage::PER_DRAW;
            Set( AddBinding( *bindSky, PerDrawSlot::TEX_0, ShaderStageVisibility::COMPUTE )._data, sky->texture(), sky->_descriptor._sampler );
            GFX::EnqueueCommand<GFX::DispatchShaderTaskCommand>( bufferInOut )->_workGroupSize = { ( LightingVolumeBlock::SKY_ELEMENTS + 63u ) / 64u, 1u, 1u };
            GFX::EnqueueCommand<GFX::EndDebugScopeCommand>( bufferInOut );
            barrier();
        }

        {
            auto bindField = GFX::EnqueueCommand<GFX::BindShaderResourcesCommand>( bufferInOut );
            bindField->_usage = DescriptorSetUsage::PER_DRAW;
            Set( AddBinding( *bindField, PerDrawSlot::SSBO_0, ShaderStageVisibility::COMPUTE )._data, plan._field );
            auto bindFeedback = GFX::EnqueueCommand<GFX::BindShaderResourcesCommand>( bufferInOut );
            bindFeedback->_usage = DescriptorSetUsage::PER_PASS;
            // Vegetation binds this slot with a range too, so the binding type stays the same within a pass.
            Set( AddBinding( *bindFeedback, PerPassSlot::VISIBLE_INSTANCE_COUNTS, ShaderStageVisibility::COMPUTE )._data, _feedbackBuffer.get(), { 0u, FEEDBACK_RECORDS } );
        }
        GFX::EnqueueCommand( bufferInOut, _updatePipeline );

        const auto dispatch = [&]( const Phase phase, const U32 groups )
        {
            PushConstantsStruct& constants = GFX::EnqueueCommand<GFX::SendPushConstantsCommand>( bufferInOut )->_fastData;
            constants.data[0] = cameraSnapshot._invViewMatrix;
            constants.data[1]._vec[0].set( to_F32( plan._volume ), to_F32( plan._step ), to_F32( to_base( phase ) ), to_F32( plan._options ) );
            constants.data[1]._vec[1].set( to_F32( plan._triangles ), plan._budget, to_F32( plan._update ), 0.f );
            GFX::EnqueueCommand<GFX::DispatchShaderTaskCommand>( bufferInOut )->_workGroupSize = { groups, 1u, 1u };
        };
        const U32 probeGroups = ( plan._probes + 63u ) / 64u;

        // Only the shadow and relight phases read its result, and later barriers cover them.
        dispatch( Phase::LAMPS, 1u );
        if ( plan._capturing )
        {
            GFX::EnqueueCommand<GFX::BeginDebugScopeCommand>( bufferInOut )->_scopeName = "GI Capture";
            Timestamp( bufferInOut, plan._update, GFX::RegionPoint::BEGIN );
            dispatch( Phase::PREPARE, std::max( 1u, ( plan._triangles + 4095u ) / 4096u ) );
            barrier();
            dispatch( Phase::PLAN, probeGroups );
            barrier();
            Timestamp( bufferInOut, plan._update, GFX::RegionPoint::INNER_BEGIN );
            dispatch( Phase::CAPTURE, plan._probes );
            Timestamp( bufferInOut, plan._update, GFX::RegionPoint::INNER_END );
            GFX::EnqueueCommand<GFX::EndDebugScopeCommand>( bufferInOut );
        }
        GFX::EnqueueCommand<GFX::BeginDebugScopeCommand>( bufferInOut )->_scopeName = "GI Shadows";
        barrier();
        dispatch( Phase::CLEAR_SHADOWS, LightingVolumeBlock::SHADOW_ELEMENTS / 64u );
        barrier();
        dispatch( Phase::SHADOWS, std::max( 1u, plan._triangles ) );
        GFX::EnqueueCommand<GFX::EndDebugScopeCommand>( bufferInOut );
        GFX::EnqueueCommand<GFX::BeginDebugScopeCommand>( bufferInOut )->_scopeName = "GI Relight";
        barrier();
        dispatch( Phase::RELIGHT, probeGroups );
        GFX::EnqueueCommand<GFX::EndDebugScopeCommand>( bufferInOut );
        if ( plan._capturing )
        {
            Timestamp( bufferInOut, plan._update, GFX::RegionPoint::END );
        }
        if ( runsAsync )
        {
            GFX::EnqueueCommand<GFX::EndAsyncComputeCommand>( bufferInOut );
            GFX::EnqueueCommand<GFX::WaitAsyncComputeCommand>( bufferInOut );
        }
        Barrier( bufferInOut, *_probeBuffer, BufferSyncUsage::GPU_WRITE_TO_GPU_READ );

        if ( plan._capturing )
        {
            Barrier( bufferInOut, *_feedbackBuffer, BufferSyncUsage::GPU_WRITE_TO_CPU_READ );
            const U32 slot = plan._update % FEEDBACK_RECORDS;
            auto read = GFX::EnqueueCommand<GFX::ReadBufferDataCommand>( bufferInOut );
            read->_buffer = _feedbackBuffer.get();
            read->_offsetElementCount = 0u; // One record alone can start off the device's storage alignment.
            read->_elementCount = FEEDBACK_RECORDS;
            read->_target = { _feedback[slot].data(), sizeof( _feedback[slot] ) };
            read->_completed = &_feedbackReady[slot];
        }
    }

    void VolumeGI::collectResults() noexcept
    {
        for ( RegionTiming timing{}; _context.gfx().readRegionTiming( timing ); )
        {
            _pacer.measured( timing._tag, timing._outerMS, timing._innerMS, timing._overlapped );
        }
        for ( size_t i = 0u; i < _feedback.size(); ++i )
        {
            if ( _feedbackReady[i].exchange( false, std::memory_order_acquire ) )
            {
                applyFeedback( _feedback[i][i] );
            }
        }
    }

    void VolumeGI::applyFeedback( const uint4& record ) noexcept
    {
        const auto [update, waitingLooks, granted, wanted] = std::bit_cast<std::array<U32, 4>>( record );
        _pacer.completed( update, granted, wanted );

        const PastUpdate& past = _pastUpdates[update % _pastUpdates.size()];
        Volume* volume = past._update == update ? findVolume( past._guid ) : nullptr;
        if ( volume == nullptr || volume->_epoch != past._epoch )
        {
            return;
        }
        if ( waitingLooks == 0u && volume->_firstLooksStep == U32_MAX )
        {
            volume->_firstLooksStep = past._step;
        }
        if ( wanted == 0u && !volume->_captured )
        {
            volume->_captured = true;
            Console::printfn( "Lighting volume: {} probes ready after {} updates", volume->probeCount(), past._step );
        }
    }

    void VolumeGI::drawDebugView( const CameraSnapshot& cameraSnapshot, GFX::CommandBuffer& bufferInOut )
    {
        if ( _debugView == DebugView::NONE || _recordCount == 0u )
        {
            return;
        }
        const bool world = _debugView == DebugView::WORLD;

        GFX::BeginRenderPassCommand pass{};
        pass._name = "GI Debug";
        pass._target = RenderTargetNames::SCREEN;
        pass._descriptor._drawMask[to_base( GFXDevice::ScreenTargets::ALBEDO )] = true;
        pass._descriptor._keepMSAADataAfterResolve = true;
        if ( world )
        {
            pass._clearDescriptor[to_base( RTColourAttachmentSlot::SLOT_0 )] = { DefaultColours::BLACK, true };
            pass._clearDescriptor[RT_DEPTH_ATTACHMENT_IDX] = DEFAULT_DEPTH_CLEAR_ENTRY;
        }
        GFX::EnqueueCommand( bufferInOut, pass );
        GFX::EnqueueCommand<GFX::PushCameraCommand>( bufferInOut )->_cameraSnapshot = cameraSnapshot;
        GFX::EnqueueCommand( bufferInOut, _debugPipelines[world ? 0u : 1u] );
        {
            auto bind = GFX::EnqueueCommand<GFX::BindShaderResourcesCommand>( bufferInOut );
            bind->_usage = DescriptorSetUsage::PER_PASS;
            Set( AddBinding( *bind, PerPassSlot::GI_PROBES, ShaderStageVisibility::VERTEX_FRAGMENT_COMPUTE )._data, _probeBuffer.get() );
        }
        for ( const Volume& volume : _volumes )
        {
            const U32 vertexCount = world ? volume._triangles * 3u : volume.probeCount() * 6u;
            if ( !volume.ready() || vertexCount == 0u )
            {
                continue;
            }
            const auto record = std::ranges::find( _records.begin(), _records.begin() + _recordCount, to_I32( volume._firstElement ), []( const LightingVolumeRecord& r ) { return r._cells.w; } );
            if ( record == _records.begin() + _recordCount )
            {
                continue;
            }
            if ( world )
            {
                auto bind = GFX::EnqueueCommand<GFX::BindShaderResourcesCommand>( bufferInOut );
                bind->_usage = DescriptorSetUsage::PER_DRAW;
                Set( AddBinding( *bind, PerDrawSlot::SSBO_0, ShaderStageVisibility::VERTEX )._data, volume._field.get() );
            }
            PushConstantsStruct& constants = GFX::EnqueueCommand<GFX::SendPushConstantsCommand>( bufferInOut )->_fastData;
            constants.data[0]._vec[0] = record->_centre;
            constants.data[0]._vec[1] = record->_axisX;
            constants.data[0]._vec[2] = record->_axisY;
            constants.data[0]._vec[3] = record->_axisZ;
            for ( U8 i = 0u; i < 4u; ++i )
            {
                constants.data[1]._vec[0][i] = std::bit_cast<F32>( record->_cells[i] );
                constants.data[1]._vec[1][i] = std::bit_cast<F32>( record->_offsets[i] );
            }
            constants.data[1]._vec[2].set( _context.config().rendering.postFX.toneMap.manualExposureFactor, 0.f, 0.f, 0.f );

            GFX::EnqueueCommand<GFX::DrawCommand>( bufferInOut )->_drawCommands.emplace_back()._cmd.vertexCount = vertexCount;
        }
        GFX::EnqueueCommand<GFX::PopCameraCommand>( bufferInOut );
        GFX::EnqueueCommand<GFX::EndRenderPassCommand>( bufferInOut );
    }
} // namespace Divide
