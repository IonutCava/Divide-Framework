

#include "Headers/NavMesh.h"
#include "Headers/NavMeshDebugDraw.h"
#include "Headers/NavMeshAtomicFile.h"
#include "Headers/NavMeshConfigParser.h"
#include "AI/PathFinding/Headers/DivideRecast.h"

#include "Core/Headers/PlatformContext.h"
#include "Core/Time/Headers/ProfileTimer.h"
#include "Managers/Headers/ProjectManager.h"

#include "Platform/File/Headers/FileManagement.h"
#include "Graphs/Headers/SceneGraphNode.h"
#include "ECS/Components/Headers/BoundsComponent.h"
#include "Utility/Headers/Localization.h"

#include <recastnavigation/RecastDump.h>
#include <recastnavigation/DetourDebugDraw.h>
#include <recastnavigation/RecastDebugDraw.h>

#include <SimpleIni.h>

#if defined(IS_WINDOWS_BUILD)
#include <process.h>
#else
#include <unistd.h>
#endif

namespace Divide::AI::Navigation
{
    ResourcePath MakeTemporaryFilePath( const ResourcePath& finalPath )
    {
        static std::atomic<U64> s_sequence{ 0u };
#if defined(IS_WINDOWS_BUILD)
        const U64 processId = to_U64( _getpid() );
#else
        const U64 processId = to_U64( getpid() );
#endif
        const U64 writeId = s_sequence.fetch_add( 1u, std::memory_order_relaxed );

        return finalPath + ( ".tmp." + std::to_string( processId ) + "." + std::to_string( writeId ) );
    }

    namespace
    {
        template<typename T>
        void HashValue(U64& hash, const T& value) noexcept
        {
            const U8* bytes = reinterpret_cast<const U8*>(&value);
            for (size_t i = 0u; i < sizeof(T); ++i)
            {
                hash ^= bytes[i];
                hash *= 1099511628211ULL;
            }
        }

        U64 HashNavigationConfig(const NavigationMeshConfig& config) noexcept
        {
            U64 hash = 14695981039346656037ULL;
            HashValue(hash, config.getCellSize());
            HashValue(hash, config.getCellHeight());
            HashValue(hash, config.getTileSize());
            HashValue(hash, config.getAgentMaxSlope());
            HashValue(hash, config.getAgentHeight());
            HashValue(hash, config.getAgentMaxClimb());
            HashValue(hash, config.getAgentRadius());
            HashValue(hash, config.getAgentWadingDepth());
            HashValue(hash, config.getEdgeMaxLen());
            HashValue(hash, config.getEdgeMaxError());
            HashValue(hash, config.getRegionMinSize());
            HashValue(hash, config.getRegionMergeSize());
            HashValue(hash, config.getVertsPerPoly());
            HashValue(hash, config.getDetailSampleDist());
            HashValue(hash, config.getDetailSampleMaxError());
            HashValue(hash, TILE_BORDER_PADDING);
            return hash;
        }

        U64 HashNavigationGeometry(const NavModelData& data) noexcept
        {
            U64 hash = 14695981039346656037ULL;
            HashValue(hash, data.getVertCount());
            HashValue(hash, data.getTriCount());

            const F32* vertices = data.getVerts();
            for (U32 i = 0u; i < data.getVertCount() * 3u; ++i)
            {
                HashValue(hash, vertices[i]);
            }

            const I32* triangles = data.getTris();
            for (U32 i = 0u; i < data.getTriCount() * 3u; ++i)
            {
                HashValue(hash, triangles[i]);
            }

            for (const SamplePolyAreas area : data.getAreaTypes())
            {
                HashValue(hash, area);
            }

            for ( const BoundingBox& volume : data._blockedVolumes )
            {
                for ( U8 i = 0u; i < 3u; ++i )
                {
                    HashValue( hash, volume._min[i] );
                    HashValue( hash, volume._max[i] );
                }
            }

            return hash;
        }
    }

    NavigationMesh::NavigationMesh( PlatformContext& context, DivideRecast& recastInterface, Scene& parentScene )
        : GUIDWrapper()
        , PlatformContextComponent( context )
        , _parentScene(parentScene)
        , _debugDrawInterface( std::make_unique<NavMeshDebugDraw>( context.gfx() ) )
        , _recastInterface( recastInterface )
    {
        _filePath   = Scene::GetSceneDataPath( parentScene, Paths::g_cacheLocation / Paths::g_navMeshesLocation );
        _configFile = (Scene::GetSceneFullPath( parentScene ) / Paths::g_navMeshesLocation / "navMeshConfig.ini").string();

        _buildThreaded = true;
        _debugDraw = false;
        _renderConnections = false;
        _renderMode = RenderMode::RENDER_NAVMESH;
        _heightField = nullptr;
        _compactHeightField = nullptr;
        _countourSet = nullptr;
        _polyMesh = nullptr;
        _polyMeshDetail = nullptr;
        _tempNavMesh = nullptr;
        _building = false;
        _sgn = nullptr;
    }

    NavMeshSnapshot::~NavMeshSnapshot()
    {
        dtFreeNavMeshQuery( _navQuery );
        dtFreeNavMesh( _navMesh );
        rcFreeContourSet( _contourSet );
        rcFreePolyMesh( _polyMesh );
        rcFreePolyMeshDetail( _polyMeshDetail );
    }

    NavigationMesh::~NavigationMesh()
    {
        _callbackLifetime.reset();
        unload();
    }

    NavMeshSnapshotPtr NavigationMesh::getSnapshot() const noexcept
    {
        LockGuard<Mutex> r_lock( _navigationMeshLock );
        return _snapshot;
    }

    bool NavigationMesh::isComplete() const noexcept
    {
        LockGuard<Mutex> r_lock( _navigationMeshLock );
        return _snapshot != nullptr && !_snapshot->_incomplete;
    }

    float3 NavigationMesh::getExtents() const noexcept
    {
        const NavMeshSnapshotPtr snapshot = getSnapshot();
        return snapshot != nullptr ? snapshot->_extents : float3{};
    }

    void NavigationMesh::commitSnapshot( std::shared_ptr<NavMeshSnapshot> snapshot,
                                         std::unique_ptr<DivideTileCache> tileCache )
    {
        std::shared_ptr<NavMeshSnapshot> oldSnapshot;
        std::unique_ptr<DivideTileCache> oldTileCache;
        {
            LockGuard<Mutex> w_lock( _navigationMeshLock );
            oldSnapshot = MOV( _snapshot );
            oldTileCache = MOV( _tileCache );
            _snapshot = MOV( snapshot );
            _tileCache = MOV( tileCache );
        }
        // Previous resources are released outside the lock; readers holding the old snapshot keep its Detour data alive.
        _debugDrawInterface->setDirty( true );
    }

    bool NavigationMesh::unload()
    {
        cancelBuild();
        stopThreadedBuild();
        _building = false;
        _fullBuildInProgress.store(false, std::memory_order_release);
        // Drop (without invoking) any pending completion callback so its owner can release whatever it captured
        _loadCompleteClbk = {};
        _buildNodeName = {};
        _pendingSnapshot.clear();
        freeIntermediates( true );
        _sgn = nullptr;
        clearStagedMesh();
        _debugDrawInterface->cancelOverride();
        commitSnapshot( nullptr, nullptr );

        return true;
    }

    void NavigationMesh::stopThreadedBuild()
    {
        if (_buildJobGUID.load(std::memory_order_acquire) != -1 && _buildTask != nullptr)
        {
            _buildJobGUID.store(-1, std::memory_order_release);
            _context.taskPool(TaskPoolType::HIGH_PRIORITY).wait( *_buildTask );
            _buildTask = nullptr;
            _fullBuildInProgress.store(false, std::memory_order_release);
        }
    }

    void NavigationMesh::clearStagedMesh()
    {
        dtFreeNavMesh( _tempNavMesh );
        _tempNavMesh = nullptr;
        _tempTileCache.reset();
        _tempConfigHash = 0u;
        _tempGeometryHash = 0u;
    }

    void NavigationMesh::freeIntermediates( const bool freeAll )
    {
        rcFreeHeightField( _heightField );
        rcFreeCompactHeightfield( _compactHeightField );
        _heightField = nullptr;
        _compactHeightField = nullptr;

        if ( !_saveIntermediates || freeAll )
        {
            rcFreeContourSet( _countourSet );
            rcFreePolyMesh( _polyMesh );
            rcFreePolyMeshDetail( _polyMeshDetail );
            _countourSet = nullptr;
            _polyMesh = nullptr;
            _polyMeshDetail = nullptr;
        }
    }

    namespace
    {
        bool charToBool( const char* val ) noexcept
        {
            return string(val).compare("true") == 0;
        }

        bool IsFiniteInRange( const F32 value, const F32 min, const F32 max ) noexcept
        {
            return std::isfinite(value) && value >= min && value <= max;
        }

        template<typename T>
        T ValidatedOrDefault( const char* section, const char* key, const T value, const T defaultValue, const bool valid )
        {
            if ( valid )
            {
                return value;
            }

            Console::warnfn( LOCALE_STR( "WARN_NAV_NAVMESH_CONFIG_INVALID_VALUE_USING_DEFAULT" ), section, key );
            return defaultValue;
        }
    }

    bool NavigationMesh::loadConfigFromFile()
    {
        // Use SimpleIni library for cross-platform INI parsing
        CSimpleIniA ini;
        ini.SetUnicode();
        const SI_Error loadResult = ini.LoadFile( _configFile.c_str() );
        if (loadResult != SI_OK ||
            !ini.GetSection("Rasterization") ||
            !ini.GetSection("Agent") ||
            !ini.GetSection("Region") ||
            !ini.GetSection("Polygonization") ||
            !ini.GetSection("DetailMesh"))
        {
            Console::printfn(LOCALE_STR( "LOG_NAV_NAVMESH_CONFIG_MISSING_OR_INCOMPLETE_USING" ),
                             _configFile);
            _configParams = NavigationMeshConfig{};
            if (loadResult != SI_OK)
            {
                return true;
            }
        }

        // Every override is validated against the built-in defaults before it reaches a setter
        const NavigationMeshConfig defaults{};
        NavigationMeshConfig candidate{};

        const auto readF32 = [&ini]( const char* section, const char* key, const F32 defaultValue, const F32 min, const F32 max, const bool maxExclusive = false )
        {
            const char* text = ini.GetValue( section, key );
            if ( text == nullptr )
            {
                return defaultValue;
            }
            F32 value = defaultValue;
            const bool parsed = NavigationMeshConfigParser::TryParseFloat( text, value );
            const bool validRange = IsFiniteInRange( value, min, max ) && ( !maxExclusive || value < max );
            return ValidatedOrDefault( section, key, value, defaultValue, parsed && validRange );
        };
        const auto readI32 = [&ini]( const char* section, const char* key, const I32 defaultValue, const I32 min, const I32 max, const bool integralDecimal = false )
        {
            const char* text = ini.GetValue( section, key );
            if ( text == nullptr )
            {
                return defaultValue;
            }
            I32 value = defaultValue;
            const bool parsed = integralDecimal ? NavigationMeshConfigParser::TryParseIntegralDecimal( text, value )
                                                : NavigationMeshConfigParser::TryParseInt( text, value );
            return ValidatedOrDefault( section, key, value, defaultValue, parsed && value >= min && value <= max );
        };

        constexpr F32 maxF32Setting = 1.0e6f;
        constexpr I32 maxI32Setting = 1'000'000;

        candidate.setCellSize( readF32( "Rasterization", "fCellSize", defaults.getCellSize(), 1.0e-3f, maxF32Setting ) );
        candidate.setCellHeight( readF32( "Rasterization", "fCellHeight", defaults.getCellHeight(), 1.0e-3f, maxF32Setting ) );
        const I32 tileSize = readI32( "Rasterization", "iTileSize", defaults.getTileSize(), 16, 128 );
        if (tileSize % 8 == 0)
        {
            candidate.setTileSize(tileSize);
        }
        else
        {
            Console::warnfn( LOCALE_STR( "WARN_NAV_NAVMESH_CONFIG_INVALID_VALUE_RASTERIZATION_ITILESIZE" ) );
        }
        candidate.setAgentHeight( readF32( "Agent", "fAgentHeight", defaults.getAgentHeight(), 1.0e-3f, maxF32Setting ) );
        candidate.setAgentRadius( readF32( "Agent", "fAgentRadius", defaults.getAgentRadius(), 0.f, maxF32Setting ) );
        const F32 defaultWadingDepth = candidate.getAgentHeight() * Config::Navigation::WADING_DEPTH_FRACTION;
        candidate.setAgentWadingDepth( readF32( "Agent", "fAgentWadingDepth", defaultWadingDepth, 0.f, maxF32Setting ) );
        candidate.setAgentMaxClimb( readF32( "Agent", "fAgentMaxClimb", defaults.getAgentMaxClimb(), 0.f, maxF32Setting ) );
        candidate.setAgentMaxSlope( readF32( "Agent", "fAgentMaxSlope", defaults.getAgentMaxSlope(), 0.f, 90.f, true ) );
        candidate.setRegionMergeSize( readI32( "Region", "fMergeSize", defaults.getRegionMergeSize(), 0, NavigationMeshConfig::MAX_REGION_SIZE, true ) );
        candidate.setRegionMinSize( readI32( "Region", "fMinSize", defaults.getRegionMinSize(), 0, NavigationMeshConfig::MAX_REGION_SIZE, true ) );
        candidate.setEdgeMaxLen( readI32( "Polygonization", "fEdgeMaxLength", defaults.getEdgeMaxLen(), 0, maxI32Setting, true ) );
        candidate.setEdgeMaxError( readF32( "Polygonization", "fEdgeMaxError", defaults.getEdgeMaxError(), 0.f, maxF32Setting ) );
        candidate.setVertsPerPoly( readI32( "Polygonization", "iVertsPerPoly", defaults.getVertsPerPoly(), 3, DT_VERTS_PER_POLYGON ) );
        candidate.setDetailSampleDist( readF32( "DetailMesh", "fDetailSampleDist", defaults.getDetailSampleDist(), 0.f, maxF32Setting ) );
        candidate.setDetailSampleMaxError( readF32( "DetailMesh", "fDetailSampleMaxError", defaults.getDetailSampleMaxError(), 0.f, maxF32Setting ) );
        candidate.setKeepInterResults( charToBool( ini.GetValue( "DetailMesh", "bKeepInterResults", "false" ) ) );

        _configParams = candidate;
        return true;
    }

    bool NavigationMesh::build( SceneGraphNode* sgn,
                                CreationCallback creationCompleteCallback,
                                const bool threaded )
    {
        PROFILE_SCOPE_AUTO( Divide::Profiler::Category::Streaming );

        if (isBuilding())
        {
            if (creationCompleteCallback)
            {
                creationCompleteCallback(this, false);
            }
            return false;
        }

        _building = true;
        _fullBuildInProgress.store(true, std::memory_order_release);
        _sgn = sgn;
        _cancelBuild = false;
        _loadCompleteClbk = MOV( creationCompleteCallback );

        if (sgn == nullptr || !loadConfigFromFile())
        {
            _building = false;
            _fullBuildInProgress.store(false, std::memory_order_release);
            if (_loadCompleteClbk)
            {
                _loadCompleteClbk(this, false);
            }
            return false;
        }

        _buildNodeName = GenerateMeshName(sgn);
        _pendingSnapshot.clear();
        const BoundsComponent* bounds = sgn->get<BoundsComponent>();
        if (bounds == nullptr ||
            !NavigationMeshLoader::CaptureSceneSnapshot(bounds->getBoundingBox(), _pendingSnapshot, sgn))
        {
            _pendingSnapshot.clear();
            _building = false;
            _fullBuildInProgress.store(false, std::memory_order_release);
            Console::errorfn(LOCALE_STR("ERROR_NAV_PARSE_FAILED"), _buildNodeName.c_str());
            if (_loadCompleteClbk)
            {
                _loadCompleteClbk(this, false);
            }
            return false;
        }

        if ( _buildThreaded && threaded )
        {
            return buildThreaded();
        }

        return buildProcess();
    }

    bool NavigationMesh::buildThreaded()
    {
        _buildTask = CreateTask( [this]( const Task& /*parentTask*/ )
                                 {
                                     buildInternal();
                                 } );
        const std::weak_ptr<U8> lifetime = _callbackLifetime;
        const I64 jobGUID = ++_buildSerial;
        _buildJobGUID.store(jobGUID, std::memory_order_release);
        _context.taskPool(TaskPoolType::HIGH_PRIORITY).enqueue(
            *_buildTask,
            TaskPriority::DONT_CARE_NO_IDLE,
            [this, lifetime, jobGUID]()
            {
                if (lifetime.expired() || _buildJobGUID.load(std::memory_order_acquire) != jobGUID)
                {
                    return;
                }

                _buildJobGUID.store(-1, std::memory_order_release);
                _buildTask = nullptr;
                _fullBuildInProgress.store(false, std::memory_order_release);
                if (CreationCallback callback = MOV( _loadCompleteClbk ))
                {
                    callback(this, _buildSucceeded.load());
                }
            });
        return true;
    }

    bool NavigationMesh::executeBuild()
    {
        Time::ProfileTimer importTimer;
        importTimer.start();

        NavModelData inputData;
        inputData.name(_buildNodeName);
        bool builtModel = false;
        {
            NavigationMeshLoader::NavSceneSnapshot snapshot = MOV(_pendingSnapshot);
            _pendingSnapshot.clear();
            if (!_cancelBuild)
            {
                builtModel = NavigationMeshLoader::BuildModelData(
                    snapshot,
                    inputData,
                    _configParams.getAgentWadingDepth(),
                    &_context.taskPool(TaskPoolType::HIGH_PRIORITY));
            }
        }
        if (_cancelBuild ||
            !builtModel ||
            !inputData.getVertCount() ||
            !inputData.getTriCount())
        {
            importTimer.stop();
            clearStagedMesh();
            freeIntermediates(true);
            if (!_cancelBuild)
            {
                Console::errorfn(LOCALE_STR("ERROR_NAV_PARSE_FAILED"), _buildNodeName.c_str());
            }
            return false;
        }

        NavMeshSnapshotPtr published;
        const GenerationResult generationResult = generateMesh(inputData);
        bool success = generationResult != GenerationResult::FAILED;
        if (success)
        {
            success = publishStagedMesh(published);
        }
        importTimer.stop();
        if (success)
        {
            Console::printfn( LOCALE_STR( "NAV_MESH_GENERATION_COMPLETE" ),
                              Time::MicrosecondsToSeconds<F32>( importTimer.get() ) );

            freeIntermediates( false );
            if (generationResult == GenerationResult::GENERATED && !saveCaches(_buildNodeName))
            {
                Console::errorfn(LOCALE_STR( "ERROR_NAV_FAILED_SAVE_NAVIGATION_MESH_CACHES" ),
                                 getCacheFilePath(_buildNodeName, "nm").string());
            }
        }
        else
        {
            clearStagedMesh();
            freeIntermediates(true);
            Console::errorfn( LOCALE_STR( "NAV_MESH_GENERATION_INCOMPLETE" ),
                              Time::MicrosecondsToSeconds<F32>( importTimer.get() ) );
        }

        return success;
    }

    void NavigationMesh::buildInternal()
    {
        PROFILE_SCOPE_AUTO( Divide::Profiler::Category::Streaming );

        _building = true;
        const bool state = executeBuild();
        _buildSucceeded = state;
        _building = false;
    }

    bool NavigationMesh::buildProcess()
    {
        _building = true;
        const bool success = executeBuild();
        _building = false;
        _fullBuildInProgress.store(false, std::memory_order_release);

        if ( CreationCallback callback = MOV( _loadCompleteClbk ) )
        {
            callback( this, success );
        }

        return success;
    }

    NavigationMesh::GenerationResult NavigationMesh::generateMesh(const NavModelData& data)
    {
        DIVIDE_ASSERT( _buildNodeName.c_str()[0] != '\0' );

        Console::printfn( LOCALE_STR( "NAV_MESH_GENERATION_START" ), _buildNodeName.c_str() );

        if ( !data.getVertCount() || !data.getTriCount() )
        {
            return GenerationResult::FAILED;
        }

        const U64 configHash = HashNavigationConfig(_configParams);
        const U64 geometryHash = HashNavigationGeometry(data);
        _saveIntermediates = _configParams.getKeepInterResults();
        clearStagedMesh();
        freeIntermediates(true);

        if (_saveIntermediates)
        {
            rcConfig debugConfig = makeRecastConfig();
            rcCalcBounds(data.getVerts(), to_I32(data.getVertCount()), debugConfig.bmin, debugConfig.bmax);
            rcCalcGridSize(debugConfig.bmin, debugConfig.bmax, debugConfig.cs, &debugConfig.width, &debugConfig.height);

            rcContextDivide debugContext(true);
            if (!createPolyMesh(debugConfig, data, &debugContext))
            {
                Console::warnfn(LOCALE_STR( "WARN_NAV_FAILED_RETAIN_RECAST_DEBUG_INTERMEDIATES_USING" ),
                                _buildNodeName.c_str());
                freeIntermediates(true);
            }
        }

        // A cache hit cannot provide Recast debug intermediates, so bypass it when they are requested.
        if (!_saveIntermediates)
        {
            NavMeshPtr cachedMesh( nullptr, &dtFreeNavMesh );
            if ( loadCache( _buildNodeName, configHash, geometryHash, cachedMesh, _tempTileCache, _tempExtents ) )
            {
                _tempNavMesh = cachedMesh.release();
                _tempConfigHash = configHash;
                _tempGeometryHash = geometryHash;
                return GenerationResult::CACHE_HIT;
            }
        }

        rcConfig cfg = makeRecastConfig();
        rcCalcBounds( data.getVerts(), to_I32( data.getVertCount() ), cfg.bmin, cfg.bmax );
        Console::printfn( LOCALE_STR( "NAV_MESH_BOUNDS" ), cfg.bmax[0], cfg.bmax[1],
                          cfg.bmax[2], cfg.bmin[0], cfg.bmin[1], cfg.bmin[2] );

        std::unique_ptr<DivideTileCache> tileCache = DivideTileCache::Create( cfg );
        if ( !tileCache )
        {
            return GenerationResult::FAILED;
        }

        NavMeshPtr navMesh = tileCache->createNavMesh();
        if ( !navMesh )
        {
            Console::errorfn( LOCALE_STR( "ERROR_NAV_DT_INIT" ), _fileName.c_str() );
            return GenerationResult::FAILED;
        }

        rcContextDivide ctx( true );
        TileRange fullRange;
        fullRange._minX = 0;
        fullRange._minY = 0;
        fullRange._maxX = tileCache->grid()._tilesX - 1;
        fullRange._maxY = tileCache->grid()._tilesY - 1;

        StagedTiles staged;
        if ( !tileCache->stageTiles( data, fullRange, ctx, &_cancelBuild, staged ) ||
             tileCache->commitTiles( staged, *navMesh, nullptr ) != TileCommitResult::COMMITTED )
        {
            return GenerationResult::FAILED;
        }

        _tempExtents = float3( cfg.bmax[0] - cfg.bmin[0],
                               cfg.bmax[1] - cfg.bmin[1],
                               cfg.bmax[2] - cfg.bmin[2] );
        _tempNavMesh = navMesh.release();
        _tempTileCache = MOV( tileCache );
        _tempConfigHash = configHash;
        _tempGeometryHash = geometryHash;
        return GenerationResult::GENERATED;
    }

    rcConfig NavigationMesh::makeRecastConfig() const
    {
        rcConfig cfg;
        memset( &cfg, 0, sizeof cfg );

        cfg.cs = _configParams.getCellSize();
        cfg.ch = _configParams.getCellHeight();
        cfg.walkableHeight = _configParams.base_getWalkableHeight();
        cfg.walkableClimb = _configParams.base_getWalkableClimb();
        cfg.walkableRadius = _configParams.base_getWalkableRadius();
        cfg.walkableSlopeAngle = _configParams.getAgentMaxSlope();
        cfg.borderSize = cfg.walkableRadius + TILE_BORDER_PADDING;
        cfg.detailSampleDist = _configParams.getDetailSampleDist();
        cfg.detailSampleMaxError = _configParams.getDetailSampleMaxError();
        cfg.maxEdgeLen = _configParams.getEdgeMaxLen();
        cfg.maxSimplificationError = _configParams.getEdgeMaxError();
        cfg.maxVertsPerPoly = _configParams.getVertsPerPoly();
        cfg.minRegionArea = _configParams.base_getMinRegionArea();
        cfg.mergeRegionArea = _configParams.base_getMergeRegionArea();
        cfg.tileSize = _configParams.getTileSize();
        return cfg;
    }

    bool NavigationMesh::rebuildRegion( SceneGraphNode* sgn, const BoundingBox& changedBounds )
    {
        PROFILE_SCOPE_AUTO( Divide::Profiler::Category::Streaming );

        if ( sgn == nullptr || sgn != _sgn || !isReady() || !_tileCache )
        {
            Console::errorfn( LOCALE_STR( "ERROR_NAV_NAVIGATION_MESH_REGION_REBUILD_REQUIRES_ITS" ) );
            return false;
        }

        const BoundsComponent* bounds = sgn->get<BoundsComponent>();
        NavigationMeshLoader::NavSceneSnapshot sceneSnapshot;
        if ( bounds == nullptr ||
             !NavigationMeshLoader::CaptureSceneSnapshot( bounds->getBoundingBox(), sceneSnapshot, sgn ) )
        {
            Console::errorfn( LOCALE_STR( "ERROR_NAV_PARSE_FAILED" ), _buildNodeName.c_str() );
            return false;
        }

        return rebuildRegion( sgn, changedBounds, sceneSnapshot );
    }

    bool NavigationMesh::rebuildRegion( const SceneGraphNode* sgn,
                                        const BoundingBox& changedBounds,
                                        const NavigationMeshLoader::NavSceneSnapshot& sceneSnapshot )
    {
        PROFILE_SCOPE_AUTO( Divide::Profiler::Category::Streaming );

        if ( sgn == nullptr || sgn != _sgn || !isReady() || !_tileCache )
        {
            Console::errorfn( LOCALE_STR( "ERROR_NAV_NAVIGATION_MESH_REGION_REBUILD_REQUIRES_ITS" ) );
            return false;
        }

        if ( isFullBuildInProgress() || _building.exchange( true, std::memory_order_acq_rel ) )
        {
            Console::errorfn( LOCALE_STR( "ERROR_NAV_NAVIGATION_MESH_REGION_REBUILD_REQUESTED_WHILE" ) );
            return false;
        }

        _cancelBuild = false;
        const bool success = rebuildRegionInternal( changedBounds, sceneSnapshot );
        if ( !success )
        {
            // The edit's region keeps old tiles. A later edit elsewhere would store them under the new geometry hash,
            // so the next edit rebuilds everything instead.
            LockGuard<Mutex> w_lock( _navigationMeshLock );
            if ( _snapshot != nullptr )
            {
                _snapshot->_needsFullRebuild = true;
            }
        }
        _building = false;
        return success;
    }

    bool NavigationMesh::rebuildRegionInternal( const BoundingBox& changedBounds,
                                                const NavigationMeshLoader::NavSceneSnapshot& sceneSnapshot )
    {
        Time::ProfileTimer rebuildTimer;
        rebuildTimer.start();
        const NavMeshSnapshotPtr snapshot = getSnapshot();
        if (snapshot == nullptr || snapshot->_navMesh == nullptr || !_tileCache)
        {
            return false;
        }

        NavModelData data;
        data.clear();
        const Str<256>& nodeName = _buildNodeName;
        data.name( nodeName );
        if ( !NavigationMeshLoader::BuildModelData( sceneSnapshot,
                                                    data,
                                                    _configParams.getAgentWadingDepth(),
                                                    &_context.taskPool( TaskPoolType::HIGH_PRIORITY ) ) )
        {
            Console::errorfn( LOCALE_STR( "ERROR_NAV_PARSE_FAILED" ), data.name().c_str() );
            return false;
        }

        if ( !data.getVertCount() || !data.getTriCount() )
        {
            Console::errorfn( LOCALE_STR( "ERROR_NAV_NAVIGATION_REGION_REBUILD_FOUND_NO_SOURCE" ), data.name().c_str() );
            return false;
        }

        F32 geometryMin[3];
        F32 geometryMax[3];
        rcCalcBounds( data.getVerts(), to_I32( data.getVertCount() ), geometryMin, geometryMax );
        const U64 geometryHash = HashNavigationGeometry( data );

        const auto rebuildFullMesh = [this, &data, &nodeName]() -> bool
        {
            NavMeshSnapshotPtr published;
            const GenerationResult generationResult = generateMesh(data);
            if ( generationResult == GenerationResult::FAILED || !publishStagedMesh(published) )
            {
                clearStagedMesh();
                freeIntermediates(true);
                return false;
            }
            freeIntermediates(false);
            if ( generationResult == GenerationResult::GENERATED && !saveCaches(nodeName) )
            {
                Console::errorfn( LOCALE_STR( "ERROR_NAV_FAILED_SAVE_NAVIGATION_MESH_CACHES" ),
                                  getCacheFilePath(nodeName, "nm").string() );
            }
            return true;
        };

        if ( snapshot->_needsFullRebuild )
        {
            Console::printfn( LOCALE_STR( "LOG_NAV_EARLIER_NAVIGATION_EDIT_FAILED_RUNNING_FULL" ) );
            return rebuildFullMesh();
        }

        if ( !GridContainsBounds( _tileCache->grid(), geometryMin, geometryMax ) )
        {
            Console::printfn( LOCALE_STR( "LOG_NAV_NAVIGATION_GEOMETRY_NO_LONGER_FITS_TILE" ) );
            return rebuildFullMesh();
        }

        TileRange range;
        const F32 changedMin[3] = { changedBounds._min.x, changedBounds._min.y, changedBounds._min.z };
        const F32 changedMax[3] = { changedBounds._max.x, changedBounds._max.y, changedBounds._max.z };
        if ( !CalcAffectedTileRange( _tileCache->grid(), changedMin, changedMax, range ) )
        {
            if ( geometryHash == snapshot->_geometryHash )
            {
                return true;
            }

            Console::printfn( LOCALE_STR( "LOG_NAV_NAVIGATION_EDIT_DID_NOT_OVERLAP_CURRENT" ) );
            return rebuildFullMesh();
        }

        {
            rcContextDivide ctx( true );
            StagedTiles staged;
            if ( !_tileCache->stageTiles( data, range, ctx, &_cancelBuild, staged ) )
            {
                return false;
            }

            const TileCommitResult commit = _tileCache->commitTiles( staged, *snapshot->_navMesh, &_navigationMeshLock );
            if ( commit == TileCommitResult::REJECTED )
            {
                return false;
            }
            if ( commit == TileCommitResult::PARTIAL )
            {
                {
                    LockGuard<Mutex> w_lock( _navigationMeshLock );
                    if (_snapshot.get() == snapshot.get())
                    {
                        _snapshot->_cacheValid = false;
                        _snapshot->_needsFullRebuild = true;
                        _snapshot->_incomplete = true;
                    }
                    _debugDrawInterface->setDirty( true );
                }
                // The capture holds the whole source geometry, so replace the damaged mesh now rather than at the next edit.
                Console::errorfn( LOCALE_STR( "ERROR_NAV_NAVIGATION_REGION_REBUILD_FAILED_WHILE_REPLACING" ) );
                return rebuildFullMesh();
            }
        }

        {
            LockGuard<Mutex> w_lock( _navigationMeshLock );
            if (_snapshot.get() != snapshot.get())
            {
                return false;
            }
            _snapshot->_geometryHash = geometryHash;
            _snapshot->_cacheValid = true;
            _snapshot->_extents = float3( geometryMax[0] - geometryMin[0],
                                          geometryMax[1] - geometryMin[1],
                                          geometryMax[2] - geometryMin[2] );
            _debugDrawInterface->setDirty( true );
        }

        rebuildTimer.stop();
        Console::printfn( LOCALE_STR( "LOG_NAV_NAVIGATION_REGION_REBUILD_TOUCHED_TILES_SECONDS" ),
                          range.tileCount(),
                          Time::MicrosecondsToSeconds<F32>( rebuildTimer.get() ) );

        if ( !saveCaches( nodeName ) )
        {
            Console::errorfn( LOCALE_STR( "ERROR_NAV_FAILED_SAVE_NAVIGATION_MESH_CACHES" ),
                              getCacheFilePath( nodeName, "nm" ).string() );
        }

        return true;
    }

    namespace
    {
        constexpr U16 NAV_QUERY_MAX_NODES = 2048u;

        /// Takes ownership of 'navMesh' only on success; the caller keeps ownership on failure
        std::shared_ptr<NavMeshSnapshot> CreateSnapshot( dtNavMesh*& navMesh,
                                                         const float3& extents,
                                                         const U64 configHash,
                                                         const U64 geometryHash )
        {
            if ( navMesh == nullptr )
            {
                return nullptr;
            }

            dtNavMeshQuery* query = dtAllocNavMeshQuery();
            if ( query == nullptr || dtStatusFailed( query->init( navMesh, NAV_QUERY_MAX_NODES ) ) )
            {
                dtFreeNavMeshQuery( query );
                return nullptr;
            }

            std::shared_ptr<NavMeshSnapshot> snapshot = std::make_shared<NavMeshSnapshot>();
            snapshot->_navMesh = navMesh;
            snapshot->_navQuery = query;
            snapshot->_extents = extents;
            snapshot->_configHash = configHash;
            snapshot->_geometryHash = geometryHash;
            navMesh = nullptr;
            return snapshot;
        }
    }

    bool NavigationMesh::publishStagedMesh( NavMeshSnapshotPtr& publishedOut )
    {
        if (_tempNavMesh == nullptr || !_tempTileCache)
        {
            return false;
        }

        std::shared_ptr<NavMeshSnapshot> snapshot = CreateSnapshot( _tempNavMesh, _tempExtents, _tempConfigHash, _tempGeometryHash );
        if (snapshot == nullptr)
        {
            return false;
        }

        if ( _saveIntermediates )
        {
            snapshot->_contourSet = _countourSet;
            snapshot->_polyMesh = _polyMesh;
            snapshot->_polyMeshDetail = _polyMeshDetail;
            _countourSet = nullptr;
            _polyMesh = nullptr;
            _polyMeshDetail = nullptr;
        }

        publishedOut = snapshot;
        commitSnapshot( MOV( snapshot ), MOV(_tempTileCache) );
        _tempConfigHash = 0u;
        _tempGeometryHash = 0u;
        return true;
    }

    void NavigationMesh::setRenderMode(const RenderMode& mode) noexcept
    {
        if (_renderMode != mode)
        {
            _renderMode = mode;
            _debugDrawInterface->setDirty(true);
        }
    }

    void NavigationMesh::setRenderConnections(const bool state) noexcept
    {
        if (_renderConnections != state)
        {
            _renderConnections = state;
            _debugDrawInterface->setDirty(true);
        }
    }

    bool NavigationMesh::createPolyMesh( const rcConfig& cfg, const NavModelData& data, rcContextDivide* ctx )
    {
        // Create a heightfield to voxelise our input geometry
        _heightField = rcAllocHeightfield();

        if ( !_heightField )
        {
            Console::errorfn( LOCALE_STR( "ERROR_NAV_OUT_OF_MEMORY" ), "rcAllocHeightfield", _fileName.c_str() );
            return false;
        }

        ctx->resetTimers();
        ctx->startTimer( RC_TIMER_TOTAL );
        ctx->log( RC_LOG_PROGRESS, "Building navigation:" );
        ctx->log( RC_LOG_PROGRESS, " - %d x %d cells", cfg.width, cfg.height );
        ctx->log( RC_LOG_PROGRESS, " - %.1fK verts, %.1fK tris",
                  data.getVertCount() / 1000.0f, data.getTriCount() / 1000.0f );

        if ( !rcCreateHeightfield( ctx, *_heightField, cfg.width, cfg.height,
                                   cfg.bmin, cfg.bmax, cfg.cs, cfg.ch ) )
        {
            Console::errorfn( LOCALE_STR( "ERROR_NAV_HEIGHTFIELD" ), _fileName.c_str() );
            return false;
        }

        vector<U8> areas(data.getTriCount(), 0u);
        const vector<SamplePolyAreas>& areaTypes = data.getAreaTypes();
        if (areaTypes.size() != data.getTriCount())
        {
            Console::errorfn(LOCALE_STR("ERROR_NAV_PARSE_FAILED"), _fileName.c_str());
            return false;
        }

        // Filter triangles by angle and rasterize
        MarkNavigationTriangles( ctx, cfg.walkableSlopeAngle, data.getVerts(), to_I32(data.getVertCount()),
                                 data.getTris(), to_I32(data.getTriCount()), areaTypes.data(), areas.data() );

        rcRasterizeTriangles( ctx, data.getVerts(), data.getVertCount(),
                              data.getTris(), areas.data(), data.getTriCount(),
                              *_heightField, cfg.walkableClimb );

        // Filter out areas with low ceilings and other stuff
        rcFilterLowHangingWalkableObstacles( ctx, cfg.walkableClimb, *_heightField );

        rcFilterLedgeSpans( ctx, cfg.walkableHeight, cfg.walkableClimb,
                            *_heightField );

        rcFilterWalkableLowHeightSpans( ctx, cfg.walkableHeight, *_heightField );

        _compactHeightField = rcAllocCompactHeightfield();

        if ( !_compactHeightField ||
             !rcBuildCompactHeightfield( ctx, cfg.walkableHeight, cfg.walkableClimb,
                                         *_heightField, *_compactHeightField ) )
        {
            Console::errorfn( LOCALE_STR( "ERROR_NAV_COMPACT_HEIGHTFIELD" ), _fileName.c_str() );
            return false;
        }

        if ( !rcErodeWalkableArea( ctx, cfg.walkableRadius, *_compactHeightField ) )
        {
            Console::errorfn( LOCALE_STR( "ERROR_NAV_WALKABLE" ), _fileName.c_str() );
            return false;
        }
        MarkBlockedVolumes( *ctx, data, *_compactHeightField );

        if constexpr( false )
        {
            if ( !rcBuildRegionsMonotone( ctx, *_compactHeightField, cfg.borderSize, cfg.minRegionArea, cfg.mergeRegionArea ) )
            {
                Console::errorfn( LOCALE_STR( "ERROR_NAV_REGIONS" ), _fileName.c_str() );
                return false;
            }
        }
        else
        {
            if ( !rcBuildDistanceField( ctx, *_compactHeightField ) )
            {
                return false;
            }

            if ( !rcBuildRegions( ctx, *_compactHeightField, cfg.borderSize,
                                  cfg.minRegionArea, cfg.mergeRegionArea ) )
            {
                return false;
            }
        }

        _countourSet = rcAllocContourSet();
        if ( !_countourSet ||
             !rcBuildContours( ctx, *_compactHeightField, cfg.maxSimplificationError,
                               cfg.maxEdgeLen, *_countourSet ) )
        {
            Console::errorfn( LOCALE_STR( "ERROR_NAV_COUNTOUR" ), _fileName.c_str() );
            return false;
        }

        _polyMesh = rcAllocPolyMesh();
        if ( !_polyMesh ||
             !rcBuildPolyMesh( ctx, *_countourSet, cfg.maxVertsPerPoly, *_polyMesh ) )
        {
            Console::errorfn( LOCALE_STR( "ERROR_NAV_POLY_MESH" ), _fileName.c_str() );
            return false;
        }

        for (I32 i = 0; i < _polyMesh->npolys; ++i)
        {
            _polyMesh->flags[i] = PolyFlagsForArea(_polyMesh->areas[i]);
        }

        _polyMeshDetail = rcAllocPolyMeshDetail();
        if ( !_polyMeshDetail ||
             !rcBuildPolyMeshDetail( ctx, *_polyMesh, *_compactHeightField,
                                     cfg.detailSampleDist, cfg.detailSampleMaxError,
                                     *_polyMeshDetail ) )
        {
            Console::errorfn( LOCALE_STR( "ERROR_NAV_POLY_MESH_DETAIL" ), _fileName.c_str() );
            return false;
        }

        ctx->stopTimer( RC_TIMER_TOTAL );
        duLogBuildTimes( *ctx, ctx->getAccumulatedTime( RC_TIMER_TOTAL ) );
        ctx->log( RC_LOG_PROGRESS, ">> Polymesh: %d vertices  %d polygons",
                  _polyMesh->nverts, _polyMesh->npolys );

        Console::printfn(
            LOCALE_STR( "LOG_NAV_RC_LOG_PROGRESS_POLYMESH_VERTICES_POLYGONS" ),
            _polyMesh->nverts, _polyMesh->npolys,
            to_F32( ctx->getAccumulatedTime( RC_TIMER_TOTAL ) / 1000.0f ) );

        return true;
    }

    bool NavigationMesh::createNavigationMesh( dtNavMeshCreateParams& params )
    {

        U8* tileData = nullptr;
        I32 tileDataSize = 0;
        if ( !dtCreateNavMeshData( &params, &tileData, &tileDataSize ) )
        {
            Console::errorfn( LOCALE_STR( "ERROR_NAV_MESH_DATA" ), _fileName.c_str() );
            return false;
        }

        std::unique_ptr<U8, decltype(&dtFree)> tileDataOwner(tileData, &dtFree);
        _tempNavMesh = dtAllocNavMesh();
        if ( !_tempNavMesh )
        {
            Console::errorfn( LOCALE_STR( "ERROR_NAV_DT_OUT_OF_MEMORY" ), _fileName.c_str() );
            return false;
        }

        const dtStatus s = _tempNavMesh->init( tileData, tileDataSize, DT_TILE_FREE_DATA );
        if ( dtStatusFailed( s ) )
        {
            Console::errorfn( LOCALE_STR( "ERROR_NAV_DT_INIT" ), _fileName.c_str() );
            dtFreeNavMesh(_tempNavMesh);
            _tempNavMesh = nullptr;
            return false;
        }
        tileDataOwner.release();

        return true;
    }

    void NavigationMesh::draw( const bool force, GFX::CommandBuffer& bufferInOut, GFX::MemoryBarrierCommand& memCmdInOut )
    {
        _debugDrawInterface->paused( !_debugDraw && !force );

        const bool building = _building;
        if (_lastDrawBuildingState != building)
        {
            _lastDrawBuildingState = building;
            _debugDrawInterface->setDirty(true);
            if (building)
            {
                _debugDrawInterface->overrideColour(duRGBA(255, 0, 0, 80));
            }
            else
            {
                _debugDrawInterface->cancelOverride();
            }
        }

        // Intermediate modes fall back to the navigation mesh unless this build retained their Recast data.
        RenderMode mode = _renderMode;

        if ( building )
        {
            mode = RenderMode::RENDER_NAVMESH;
        }

        _debugDrawInterface->beginBatch();

        if ( _debugDrawInterface->batchActive() )
        {
            LockGuard<Mutex> drawLock(_navigationMeshLock);
            const NavMeshSnapshotPtr snapshot = _snapshot;
            if ( snapshot != nullptr )
            {
                // Intermediate modes need retained Recast data (bKeepInterResults); fall back to the navmesh otherwise
                const bool hasIntermediate = (mode == RenderMode::RENDER_CONTOURS   && snapshot->_contourSet    != nullptr) ||
                                             (mode == RenderMode::RENDER_POLYMESH   && snapshot->_polyMesh      != nullptr) ||
                                             (mode == RenderMode::RENDER_DETAILMESH && snapshot->_polyMeshDetail != nullptr);
                if ( !hasIntermediate && mode != RenderMode::RENDER_PORTALS )
                {
                    mode = RenderMode::RENDER_NAVMESH;
                }

                switch ( mode )
                {
                    case RenderMode::RENDER_NAVMESH:
                        duDebugDrawNavMesh( _debugDrawInterface.get(), *snapshot->_navMesh, 0 );
                        break;
                    case RenderMode::RENDER_CONTOURS:
                        duDebugDrawContours( _debugDrawInterface.get(), *snapshot->_contourSet );
                        break;
                    case RenderMode::RENDER_POLYMESH:
                        duDebugDrawPolyMesh( _debugDrawInterface.get(), *snapshot->_polyMesh );
                        break;
                    case RenderMode::RENDER_DETAILMESH:
                        duDebugDrawPolyMeshDetail( _debugDrawInterface.get(), *snapshot->_polyMeshDetail );
                        break;
                    case RenderMode::RENDER_PORTALS:
                        duDebugDrawNavMeshPortals( _debugDrawInterface.get(), *snapshot->_navMesh );
                        break;

                    default:
                        break;
                }

                if ( !building && _renderConnections && snapshot->_contourSet != nullptr )
                {
                    duDebugDrawRegionConnections( _debugDrawInterface.get(), *snapshot->_contourSet );
                }
            }
        }

        _debugDrawInterface->endBatch();

        _debugDrawInterface->toCommandBuffer( bufferInOut, memCmdInOut );
    }


    ResourcePath NavigationMesh::getCacheFilePath(const SceneGraphNode* sgn, const char* extension) const
    {
        return sgn == nullptr ? ResourcePath{} : getCacheFilePath(GenerateMeshName(sgn), extension);
    }

    ResourcePath NavigationMesh::getCacheFilePath(const Str<256>& nodeName, const char* extension) const
    {
        const string fileName = Util::StringFormat("{}{}.{}", _fileName, nodeName.c_str(), extension);
        return _filePath / fileName;
    }

    bool NavigationMesh::loadCache(const Str<256>& nodeName,
                                   const U64 configHash,
                                   const U64 geometryHash,
                                   NavMeshPtr& navMeshOut,
                                   std::unique_ptr<DivideTileCache>& tileCacheOut,
                                   float3& extentsOut) const
    {
        // The tile-cache sidecar is the source of truth: without a valid one we cannot rebuild tiles locally.
        const string sidecarFile = getCacheFilePath(nodeName, "tilecache").string();
        std::unique_ptr<DivideTileCache> tileCache = DivideTileCache::Load(sidecarFile.c_str(), makeRecastConfig(), configHash, geometryHash);
        if (!tileCache)
        {
            return false;
        }

        NavMeshPtr mesh(nullptr, &dtFreeNavMesh);
        float3 extents(tileCache->grid()._maxBound[0] - tileCache->grid()._origin[0],
                       tileCache->grid()._maxBound[1] - tileCache->grid()._origin[1],
                       tileCache->grid()._maxBound[2] - tileCache->grid()._origin[2]);

        // The .nm file is an optimisation: reuse it when valid, otherwise rebuild Detour tiles from the layers.
        const string sourceFile = getCacheFilePath(nodeName, "nm").string();
        FilePtr fp(std::fopen(sourceFile.c_str(), "rb"));
        if (fp)
        {
            NavMeshSetHeader header{};
            bool valid = std::fread(&header, sizeof(header), 1u, fp.get()) == 1u &&
                         header.magic == NAVMESHSET_MAGIC &&
                         header.version == NAVMESHSET_VERSION &&
                         header.configHash == configHash &&
                         header.geometryHash == geometryHash &&
                         header.numTiles > 0 &&
                         header.params.maxTiles > 0 &&
                         header.numTiles <= header.params.maxTiles &&
                         tileCache->matchesNavMesh(header.params);

            NavMeshPtr temp(valid ? dtAllocNavMesh() : nullptr, &dtFreeNavMesh);
            valid = valid && temp && !dtStatusFailed(temp->init(&header.params));

            for (I32 i = 0; valid && i < header.numTiles; ++i)
            {
                NavMeshTileHeader tileHeader{};
                if (std::fread(&tileHeader, sizeof(tileHeader), 1u, fp.get()) != 1u ||
                    tileHeader.tileRef == 0u ||
                    tileHeader.dataSize <= 0 ||
                    tileHeader.dataSize > MAX_TILE_DATA_BYTES)
                {
                    valid = false;
                    break;
                }

                std::unique_ptr<U8, decltype(&dtFree)> tileData(
                    static_cast<U8*>(dtAlloc(tileHeader.dataSize, DT_ALLOC_PERM)),
                    &dtFree);
                if (!tileData ||
                    std::fread(tileData.get(), to_size(tileHeader.dataSize), 1u, fp.get()) != 1u ||
                    dtStatusFailed(temp->addTile(tileData.get(), tileHeader.dataSize, DT_TILE_FREE_DATA, tileHeader.tileRef, nullptr)))
                {
                    valid = false;
                    break;
                }
                tileData.release();
            }

            if (valid)
            {
                mesh = MOV(temp);
                extents.set(header.extents[0], header.extents[1], header.extents[2]);
            }
            else
            {
                Console::warnfn(LOCALE_STR( "WARN_NAV_NAVIGATION_MESH_CACHE_INVALID_REBUILDING_DETOUR" ), sourceFile.c_str());
            }
        }

        if (!mesh)
        {
            mesh = tileCache->createNavMesh();
            if (!mesh || !tileCache->buildAllNavMeshTiles(*mesh, &_cancelBuild))
            {
                Console::errorfn(LOCALE_STR( "ERROR_NAV_FAILED_REBUILD_DETOUR_TILES_FROM" ), sidecarFile.c_str());
                return false;
            }
        }

        navMeshOut = MOV(mesh);
        tileCacheOut = MOV(tileCache);
        extentsOut = extents;
        return true;
    }

    bool NavigationMesh::save( const SceneGraphNode* sgn )
    {
        return sgn != nullptr && saveCaches(GenerateMeshName(sgn));
    }

    bool NavigationMesh::saveCaches( const Str<256>& nodeName )
    {
        if (createDirectory(_filePath) != FileError::NONE)
        {
            return false;
        }

        LockGuard<Mutex> saveLock(_navigationMeshLock);
        if (_snapshot == nullptr || !_snapshot->_cacheValid || _snapshot->_needsFullRebuild || _snapshot->_navMesh == nullptr || _tileCache == nullptr)
        {
            return false;
        }

        // Sidecar first: a stale .nm next to a missing sidecar is rejected, never the other way round.
        const string sidecarFile = getCacheFilePath(nodeName, "tilecache").string();
        if (!_tileCache->save(sidecarFile.c_str(), _snapshot->_configHash, _snapshot->_geometryHash))
        {
            return false;
        }

        return saveSnapshot(nodeName, *_snapshot);
    }

    bool NavigationMesh::saveSnapshot( const Str<256>& nodeName, const NavMeshSnapshot& snapshot ) const
    {
        if (!snapshot._cacheValid || snapshot._navMesh == nullptr)
        {
            return false;
        }

        const dtNavMesh* navMesh = snapshot._navMesh;
        const ResourcePath cachePath = getCacheFilePath(nodeName, "nm");
        NavMeshSetHeader header{};
        memcpy( header.extents, &snapshot._extents[0], sizeof( F32 ) * 3 );
        header.magic = NAVMESHSET_MAGIC;
        header.version = NAVMESHSET_VERSION;
        header.configHash = snapshot._configHash;
        header.geometryHash = snapshot._geometryHash;

        for ( I32 i = 0; i < navMesh->getMaxTiles(); ++i )
        {
            const dtMeshTile* tile = navMesh->getTile( i );
            if ( tile != nullptr && tile->header != nullptr && tile->dataSize > 0 )
            {
                ++header.numTiles;
            }
        }
        if (header.numTiles == 0)
        {
            return false;
        }

        memcpy( &header.params, navMesh->getParams(), sizeof( dtNavMeshParams ) );
        return WriteFileAtomically(cachePath, [&]( FILE* file )
        {
            if (std::fwrite(&header, sizeof(header), 1u, file) != 1u)
            {
                return false;
            }

            for ( I32 i = 0; i < navMesh->getMaxTiles(); ++i )
            {
                const dtMeshTile* tile = navMesh->getTile( i );
                if ( tile == nullptr || tile->header == nullptr || tile->dataSize <= 0 )
                {
                    continue;
                }

                NavMeshTileHeader tileHeader;
                tileHeader.tileRef = navMesh->getTileRef( tile );
                tileHeader.dataSize = tile->dataSize;
                if (std::fwrite(&tileHeader, sizeof(tileHeader), 1u, file) != 1u ||
                    std::fwrite(tile->data, to_size(tile->dataSize), 1u, file) != 1u)
                {
                    return false;
                }
            }

            return true;
        });
    }

    Str<256> NavigationMesh::GenerateMeshName( const SceneGraphNode* sgn )
    {
        return sgn->parent() != nullptr
                              ? Str<256>(Util::StringFormat("_node_[_{}_]", sgn->name() ) )
                              : Str<256>( "_root_node" );
    }

    bool NavigationMesh::getClosestPosition( const float3& destination,
                                             const float3& extents,
                                             const F32 delta,
                                             float3& result ) const
    {
        dtPolyRef resultPoly;
        return _recastInterface.findNearestPointOnNavmesh( *this, destination, extents, delta, result, resultPoly );
    }

    bool NavigationMesh::getRandomPosition( float3& result ) const
    {
        return _recastInterface.getRandomNavMeshPoint( *this, result );
    }

    bool NavigationMesh::getRandomPositionInCircle( const float3& center,
                                                    const F32 radius,
                                                    const float3& extents,
                                                    float3& result,
                                                    const U8 maxIters ) const
    {
        return _recastInterface.getRandomPointAroundCircle( *this, center, radius, extents, result, maxIters );
    }

}  // namespace Divide::AI::Navigation
