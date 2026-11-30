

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

namespace Divide::AI::Navigation
{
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
            HashValue(hash, config.getEdgeMaxLen());
            HashValue(hash, config.getEdgeMaxError());
            HashValue(hash, config.getRegionMinSize());
            HashValue(hash, config.getRegionMergeSize());
            HashValue(hash, config.getVertsPerPoly());
            HashValue(hash, config.getDetailSampleDist());
            HashValue(hash, config.getDetailSampleMaxError());
            HashValue(hash, BORDER_PADDING);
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
        _filePath =  Scene::GetSceneFullPath( _parentScene ) / Paths::g_navMeshesLocation;
        _configFile = (_filePath / "navMeshConfig.ini").string();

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
        // Drop (without invoking) any pending completion callback so its owner can release whatever it captured
        _loadCompleteClbk = {};
        _buildInputData = {};
        _buildNodeName = {};
        freeIntermediates( true );
        _sgn = nullptr;
        clearStagedMesh();
        _debugDrawInterface->cancelOverride();
        commitSnapshot( nullptr, nullptr );

        return true;
    }

    void NavigationMesh::stopThreadedBuild()
    {
        if (_buildJobGUID != -1 && _buildTask != nullptr)
        {
            _buildJobGUID = -1;
            _context.taskPool(TaskPoolType::HIGH_PRIORITY).wait( *_buildTask );
            _buildTask = nullptr;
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

            Console::warnfn( "NavMesh config: invalid value for [{}] {}; using default.", section, key );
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
            Console::printfn("NavMesh config '{}' is missing or incomplete; using built-in defaults.",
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

        // Load all key-value pairs for the "Rasterization" section
        candidate.setCellSize( readF32( "Rasterization", "fCellSize", defaults.getCellSize(), 1.0e-3f, maxF32Setting ) );
        candidate.setCellHeight( readF32( "Rasterization", "fCellHeight", defaults.getCellHeight(), 1.0e-3f, maxF32Setting ) );
        const I32 tileSize = readI32( "Rasterization", "iTileSize", defaults.getTileSize(), 16, 128 );
        if (tileSize % 8 == 0)
        {
            candidate.setTileSize(tileSize);
        }
        else
        {
            Console::warnfn( "NavMesh config: invalid value for [Rasterization] iTileSize; using default." );
        }
        // Load all key-value pairs for the "Agent" section
        candidate.setAgentHeight( readF32( "Agent", "fAgentHeight", defaults.getAgentHeight(), 1.0e-3f, maxF32Setting ) );
        candidate.setAgentRadius( readF32( "Agent", "fAgentRadius", defaults.getAgentRadius(), 0.f, maxF32Setting ) );
        candidate.setAgentMaxClimb( readF32( "Agent", "fAgentMaxClimb", defaults.getAgentMaxClimb(), 0.f, maxF32Setting ) );
        candidate.setAgentMaxSlope( readF32( "Agent", "fAgentMaxSlope", defaults.getAgentMaxSlope(), 0.f, 90.f, true ) );
        // Load all key-value pairs for the "Region" section
        candidate.setRegionMergeSize( readI32( "Region", "fMergeSize", defaults.getRegionMergeSize(), 0, NavigationMeshConfig::MAX_REGION_SIZE, true ) );
        candidate.setRegionMinSize( readI32( "Region", "fMinSize", defaults.getRegionMinSize(), 0, NavigationMeshConfig::MAX_REGION_SIZE, true ) );
        // Load all key-value pairs for the "Polygonization" section
        candidate.setEdgeMaxLen( readI32( "Polygonization", "fEdgeMaxLength", defaults.getEdgeMaxLen(), 0, maxI32Setting, true ) );
        candidate.setEdgeMaxError( readF32( "Polygonization", "fEdgeMaxError", defaults.getEdgeMaxError(), 0.f, maxF32Setting ) );
        candidate.setVertsPerPoly( readI32( "Polygonization", "iVertsPerPoly", defaults.getVertsPerPoly(), 3, DT_VERTS_PER_POLYGON ) );
        // Load all key-value pairs for the "DetailMesh" section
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
        _sgn = sgn;
        _cancelBuild = false;
        _loadCompleteClbk = MOV( creationCompleteCallback );

        if (sgn == nullptr || !loadConfigFromFile())
        {
            _building = false;
            if (_loadCompleteClbk)
            {
                _loadCompleteClbk(this, false);
            }
            return false;
        }

        _buildNodeName = GenerateMeshName(sgn);
        _buildInputData.clear();
        _buildInputData.name(_buildNodeName);
        const BoundsComponent* bounds = sgn->get<BoundsComponent>();
        if (bounds == nullptr ||
            !NavigationMeshLoader::Parse(bounds->getBoundingBox(), _buildInputData, sgn) ||
            !_buildInputData.getVertCount() ||
            !_buildInputData.getTriCount())
        {
            Console::errorfn(LOCALE_STR("ERROR_NAV_PARSE_FAILED"), _buildNodeName.c_str());
            _buildInputData = {};
            _building = false;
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
        _buildJobGUID = jobGUID;
        _context.taskPool(TaskPoolType::HIGH_PRIORITY).enqueue(
            *_buildTask,
            TaskPriority::HIGH,
            [this, lifetime, jobGUID]()
            {
                if (lifetime.expired() || _buildJobGUID != jobGUID)
                {
                    return;
                }

                _buildJobGUID = -1;
                _buildTask = nullptr;
                if (CreationCallback callback = MOV( _loadCompleteClbk ))
                {
                    callback(this, _buildSucceeded.load());
                }
            });
        return true;
    }

    void NavigationMesh::buildInternal()
    {
        PROFILE_SCOPE_AUTO( Divide::Profiler::Category::Streaming );

        _building = true;
        Time::ProfileTimer importTimer;
        importTimer.start();
        NavMeshSnapshotPtr published;
        const GenerationResult generationResult = generateMesh(_buildInputData);
        bool state = generationResult != GenerationResult::FAILED;
        if (state)
        {
            state = publishStagedMesh(published);
        }
        importTimer.stop();
        if ( state )
        {
            Console::printfn( LOCALE_STR( "NAV_MESH_GENERATION_COMPLETE" ),
                              Time::MicrosecondsToSeconds<F32>( importTimer.get() ) );

            freeIntermediates( false );
            if (generationResult == GenerationResult::GENERATED && !saveCaches(_buildNodeName))
            {
                Console::errorfn("Failed to save the navigation mesh caches for '{}'.",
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

        _buildInputData = {};
        _buildSucceeded = state;
        _building = false;
    }

    bool NavigationMesh::buildProcess()
    {
        _building = true;
        Time::ProfileTimer importTimer;
        importTimer.start();
        NavMeshSnapshotPtr published;
        const GenerationResult generationResult = generateMesh(_buildInputData);
        bool success = generationResult != GenerationResult::FAILED;
        if (success)
        {
            success = publishStagedMesh(published);
        }
        importTimer.stop();
        if ( !success )
        {
            clearStagedMesh();
            freeIntermediates(true);
            _buildInputData = {};
            _building = false;
            if (CreationCallback callback = MOV( _loadCompleteClbk ))
            {
                callback(this, false);
            }
            Console::errorfn( LOCALE_STR( "NAV_MESH_GENERATION_INCOMPLETE" ),
                              Time::MicrosecondsToSeconds<F32>( importTimer.get() ) );
            return false;
        }

        Console::printfn( LOCALE_STR( "NAV_MESH_GENERATION_COMPLETE" ),
                          Time::MicrosecondsToSeconds<F32>( importTimer.get() ) );

        freeIntermediates( false );
        if (generationResult == GenerationResult::GENERATED && !saveCaches(_buildNodeName))
        {
            Console::errorfn("Failed to save the navigation mesh caches for '{}'.",
                             getCacheFilePath(_buildNodeName, "nm").string());
        }

        _buildInputData = {};
        _building = false;

        if ( CreationCallback callback = MOV( _loadCompleteClbk ) )
        {
            callback( this, true );
        }

        return success;
    }

    NavigationMesh::GenerationResult NavigationMesh::generateMesh(const NavModelData& data)
    {
        DIVIDE_ASSERT( _buildNodeName.c_str()[0] != '\0' );

        Console::printfn( LOCALE_STR( "NAV_MESH_GENERATION_START" ), _buildNodeName.c_str() );

        // Check for no geometry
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
                Console::warnfn("Failed to retain Recast debug intermediates for '{}'; using the tiled navigation mesh for debug drawing.",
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
             !tileCache->commitTiles( staged, *navMesh, nullptr ) )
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
            Console::errorfn( "Navigation mesh region rebuild requires its original scene node and a ready tiled mesh." );
            return false;
        }

        if ( _buildJobGUID != -1 || _building.exchange( true ) )
        {
            Console::errorfn( "Navigation mesh region rebuild requested while a build is in progress." );
            return false;
        }

        _cancelBuild = false;
        const bool success = rebuildRegionInternal( changedBounds );
        _building = false;
        return success;
    }

    bool NavigationMesh::rebuildRegionInternal( const BoundingBox& changedBounds )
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
        const Str<256> nodeName = GenerateMeshName( _sgn );
        data.name( nodeName );
        const BoundsComponent* bounds = _sgn->get<BoundsComponent>();
        if ( bounds == nullptr || !NavigationMeshLoader::Parse( bounds->getBoundingBox(), data, _sgn ) )
        {
            Console::errorfn( LOCALE_STR( "ERROR_NAV_PARSE_FAILED" ), data.name().c_str() );
            return false;
        }

        if ( !data.getVertCount() || !data.getTriCount() )
        {
            Console::errorfn( "Navigation region rebuild found no source geometry under '{}'.", data.name().c_str() );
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
                Console::errorfn( "Failed to save the navigation mesh caches for '{}'.",
                                  getCacheFilePath(nodeName, "nm").string() );
            }
            return true;
        };

        if ( !GridContainsBounds( _tileCache->grid(), geometryMin, geometryMax ) )
        {
            Console::printfn( "Navigation geometry no longer fits the tile grid; running a full tiled rebuild." );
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

            Console::printfn( "Navigation edit did not overlap the current tile grid; running a full tiled rebuild." );
            return rebuildFullMesh();
        }

        {
            rcContextDivide ctx( true );
            StagedTiles staged;
            if ( !_tileCache->stageTiles( data, range, ctx, &_cancelBuild, staged ) )
            {
                return false;
            }

            if ( !_tileCache->commitTiles( staged, *snapshot->_navMesh, &_navigationMeshLock ) )
            {
                {
                    LockGuard<Mutex> w_lock( _navigationMeshLock );
                    if (_snapshot.get() == snapshot.get())
                    {
                        _snapshot->_cacheValid = false;
                    }
                    _debugDrawInterface->setDirty( true );
                }
                Console::errorfn( "Navigation region rebuild failed while replacing tiles; the mesh may be incomplete until the next full rebuild." );
                return false;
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
        Console::printfn( "Navigation region rebuild touched {} tiles in {} seconds.",
                          range.tileCount(),
                          Time::MicrosecondsToSeconds<F32>( rebuildTimer.get() ) );

        if ( !saveCaches( nodeName ) )
        {
            Console::errorfn( "Failed to save the navigation mesh caches for '{}'.",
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

        // Reset build times gathering.
        ctx->resetTimers();
        // Start the build process.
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

        // Show performance stats.
        ctx->stopTimer( RC_TIMER_TOTAL );
        duLogBuildTimes( *ctx, ctx->getAccumulatedTime( RC_TIMER_TOTAL ) );
        ctx->log( RC_LOG_PROGRESS, ">> Polymesh: %d vertices  %d polygons",
                  _polyMesh->nverts, _polyMesh->npolys );

        Console::printfn(
            "[RC_LOG_PROGRESS] Polymesh: %d vertices  %d polygons %5.2f ms\n",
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
        std::unique_ptr<FILE, decltype(&std::fclose)> fp(std::fopen(sourceFile.c_str(), "rb"), &std::fclose);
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
                Console::warnfn("Navigation mesh cache '{}' is invalid; rebuilding Detour tiles from the tile cache.", sourceFile.c_str());
            }
        }

        if (!mesh)
        {
            mesh = tileCache->createNavMesh();
            if (!mesh || !tileCache->buildAllNavMeshTiles(*mesh, &_cancelBuild))
            {
                Console::errorfn("Failed to rebuild Detour tiles from '{}'.", sidecarFile.c_str());
                return false;
            }
        }

        navMeshOut = MOV(mesh);
        tileCacheOut = MOV(tileCache);
        extentsOut = extents;
        return true;
    }

    bool NavigationMesh::load(const SceneGraphNode* sgn)
    {
        if (sgn == nullptr)
        {
            return false;
        }

        std::error_code fileSystemError;
        if (!std::filesystem::exists(getCacheFilePath(sgn, "tilecache").fileSystemPath(), fileSystemError) && !fileSystemError)
        {
            return false;
        }

        if (!loadConfigFromFile())
        {
            return false;
        }

        // Retained Recast intermediates cannot come from the cache, so a real build is required
        if (_configParams.getKeepInterResults())
        {
            return false;
        }

        _cancelBuild = false;
        NavModelData data;
        const BoundsComponent* bounds = sgn->get<BoundsComponent>();
        if (bounds == nullptr ||
            !NavigationMeshLoader::Parse(bounds->getBoundingBox(), data, const_cast<SceneGraphNode*>(sgn)) ||
            !data.getVertCount() ||
            !data.getTriCount())
        {
            return false;
        }

        const U64 configHash = HashNavigationConfig(_configParams);
        const U64 geometryHash = HashNavigationGeometry(data);
        NavMeshPtr loadedMesh(nullptr, &dtFreeNavMesh);
        std::unique_ptr<DivideTileCache> loadedTileCache;
        float3 loadedExtents;
        const Str<256> nodeName = GenerateMeshName(sgn);
        if (!loadCache(nodeName, configHash, geometryHash, loadedMesh, loadedTileCache, loadedExtents))
        {
            return false;
        }

        dtNavMesh* loadedRaw = loadedMesh.get();
        std::shared_ptr<NavMeshSnapshot> snapshot = CreateSnapshot(loadedRaw, loadedExtents, configHash, geometryHash);
        if (snapshot == nullptr)
        {
            return false;
        }

        loadedMesh.release();
        _sgn = const_cast<SceneGraphNode*>(sgn);
        _buildNodeName = nodeName;
        commitSnapshot(MOV(snapshot), MOV(loadedTileCache));
        return true;
    }

    bool NavigationMesh::save( const SceneGraphNode* sgn )
    {
        return sgn != nullptr && saveCaches(GenerateMeshName(sgn));
    }

    bool NavigationMesh::saveCaches( const Str<256>& nodeName )
    {
        std::error_code fileSystemError;
        std::filesystem::create_directories(_filePath.fileSystemPath(), fileSystemError);
        if (fileSystemError)
        {
            return false;
        }

        LockGuard<Mutex> saveLock(_navigationMeshLock);
        if (_snapshot == nullptr || !_snapshot->_cacheValid || _snapshot->_navMesh == nullptr || _tileCache == nullptr)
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
        return WriteFileAtomically(cachePath.fileSystemPath(), [&]( FILE* file )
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
