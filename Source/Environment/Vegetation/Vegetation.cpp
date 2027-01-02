// Copyright (c) 2026 DIVIDE-Studio
// Copyright (c) 2009-2026 Ionut Cava

#include "Headers/Vegetation.h"
#include "Headers/VegetationPlacement.h"
#include "Headers/VegetationTreePlacement.h"

#include "Core/Headers/Kernel.h"
#include "Core/Time/Headers/ApplicationTimer.h"
#include "Core/Headers/ByteBuffer.h"
#include "Core/Headers/Configuration.h"
#include "Core/Headers/PlatformContext.h"
#include "Core/Resources/Headers/ResourceCache.h"

#include "Managers/Headers/ProjectManager.h"
#include "Graphs/Headers/SceneGraph.h"
#include "Graphs/Headers/SceneGraphNode.h"
#include "Scenes/Headers/SceneState.h"
#include "Scenes/Headers/Scene.h"
#include "Rendering/Camera/Headers/Camera.h"
#include "Rendering/Lighting/Headers/LightPool.h"
#include "Platform/Video/Headers/GFXDevice.h"
#include "Platform/Video/Headers/GFXRTPool.h"
#include "Platform/Video/Headers/RenderPackage.h"
#include "Platform/Video/Headers/UniformDataSnapshots.h"
#include "Geometry/Shapes/Headers/Mesh.h"
#include "Geometry/Shapes/Headers/SubMesh.h"
#include "Geometry/Material/Headers/Material.h"
#include "Environment/Terrain/Headers/Terrain.h"
#include "Environment/Terrain/Headers/TerrainChunk.h"
#include "Platform/Video/Buffers/VertexBuffer/Headers/VertexBuffer.h"
#include "Platform/Video/Headers/CommandBufferPool.h"
#include "Platform/Video/Shaders/Headers/ShaderProgram.h"
#include "Platform/File/Headers/FileManagement.h"
#include "Utility/Headers/SourceIndex.h"
#include "../Assets/Shaders/glsl/common/vegetationCanopy.cmn"

#include "ECS/Components/Headers/BoundsComponent.h"
#include "ECS/Components/Headers/RenderingComponent.h"
#include "ECS/Components/Headers/RigidBodyComponent.h"
#include "ECS/Components/Headers/TransformComponent.h"

#include <bit>
#include <numeric>
#include <ranges>
#include "Utility/Headers/Localization.h"

namespace Divide
{

    namespace
    {
        constexpr U16 GRASS_CACHE_VERSION = 12u;
        /// Camera speed, in metres per second, at which the grass behind it is fully released instead of pushed back.
        constexpr F32 g_grassCameraPushReleaseSpeed = 1.f;
        constexpr U16 TREE_CACHE_VERSION = 14u;
        /// Steps from root to tip in which grass.glsl traces a bent blade (GRASS_CARD_SEGMENTS)
        constexpr U8 g_grassCardSegments = 6u;
        /// Quads from root to tip of each grass card. Their corners lie on the traced blade, so fewer of them cut its curve
        /// shorter but leave the tip where it is.
        constexpr U8 g_grassCardRows = 3u;
        static_assert( g_grassCardSegments % g_grassCardRows == 0u, "Every row of a grass card must end on a step of the bend's trace" );
        /// Columns across each grass card. They curve its foot, and grass.glsl sways the inner ones as blade groups of their own
        /// near the camera (GRASS_CARD_COLUMNS). Three is the least that follows a foot curving both ways. The colour pass
        /// pays for every vertex.
        constexpr U8 g_grassCardColumns = 3u;
        /// A flat clutter card draws only the clump mesh's first card, which grass.glsl tells apart by its tangent: the only
        /// one whose x reaches this (GRASS_FLAT_CARD_MIN_TANGENT_X). The other cards turn far enough off the x axis.
        constexpr F32 g_grassFlatCardMinTangentX = 0.99f;
        /// Shares of the grass draw distance between which the blade groups inside a card settle into the card's own motion.
        /// The fade ends where the cull shader hands the clump to the next LoD (instanceCullVegetation.glsl).
        constexpr F32 g_grassBladeFadeStart = 0.09f;
        constexpr F32 g_grassBladeFadeEnd = 0.15f;

        /// How far a grass card's foot leaves the straight line between its ends, in metres before the clump's scale
        struct GrassCardCurve
        {
            F32 _bow{ 0.f };  ///< One arc across the whole card
            F32 _wave{ 0.f }; ///< Opposite arcs on the card's two halves
        };

        /// How far the card's foot moves off its straight line at `side`, which runs from -1 to 1 along it
        [[nodiscard]] F32 GrassCardOffset( const GrassCardCurve& curve, const F32 side ) noexcept
        {
            // The bow moves the middle by two thirds of its size and the ends by one third the other way
            return curve._bow * (2.f / 3.f - side * side) + curve._wave * std::sin( M_PI_f * side );
        }

        /// Per-frame copies of the cull constants that recorded cull dispatches read. Shared by every vegetation node.
        [[nodiscard]] UniformDataSnapshots& CullConstantSnapshots()
        {
            static UniformDataSnapshots s_snapshots{ 64u };
            return s_snapshots;
        }

        U8 TreeLoDCounterGroup()
        {
            static const U8 group = RenderingComponent::RegisterLoDCounterGroup( "trees" );
            return group;
        }

        constexpr U32 WORK_GROUP_SIZE = 64;
        // One cull workgroup walks a whole chunk: more invocations per workgroup means fewer dependent load rounds per chunk.
        // Preferred size only: it is clamped to the device limits when the cull shader is created.
        constexpr U32 CULL_WORK_GROUP_SIZE = 1024;
        constexpr I16 g_maxRadiusSteps = 512;
        constexpr F32 g_ArBase = 1.0f; // Starting radius of circle A
        constexpr F32 g_BrBase = 1.0f; // Starting radius of circle B
        constexpr F32 g_PointRadiusBaseGrass = 0.935f;
        constexpr F32 g_PointRadiusBaseTrees = 5.f;
        // Distance between concentric rings
        constexpr F32 g_distanceRingsBaseGrass = 2.35f;
        constexpr F32 g_distanceRingsBaseTrees = 2.5f;
        constexpr F32 g_slopeLimitGrass = 30.0f;
        // Compiles wind out of the grass and tree vertex shaders when the editor disables it.
        constexpr const char* g_windDisabledDefine = "VEGETATION_WIND_DISABLED";

        /// The identity of what the tree meshes of rules' layers place: descriptor's own rules, or the ones without undergrowth
        [[nodiscard]] U64 TreePlacementHash( const VegetationDescriptor& descriptor, const VegetationPlacementRules& rules, const TerrainDescriptor& terrainDescriptor )
        {
            // Scope by terrain descriptor/tree map; projects can share node and mesh names but not placement data
            U64 hash = _ID( "mixed-tree-placements-v7" );
            hash = _ID( GetVariable( terrainDescriptor, "descriptor" ).c_str(), hash );
            hash = _ID( GetVariable( terrainDescriptor, "heightfield" ).c_str(), hash );
            hash = _ID( GetVariable( terrainDescriptor, "treeMap" ).c_str(), hash );
            hash = (hash ^ (to_U64( terrainDescriptor._dimensions.x ) << 16 | terrainDescriptor._dimensions.y)) * prime_64_const;
            hash = (hash ^ std::bit_cast<U32>( terrainDescriptor._altitudeRange.x )) * prime_64_const;
            hash = (hash ^ std::bit_cast<U32>( terrainDescriptor._altitudeRange.y )) * prime_64_const;
            if ( descriptor.treeMap )
            {
                hash = _ID( descriptor.treeMap->fullPath().string().c_str(), hash );
            }
            for ( size_t i = 0u; i < descriptor.treeMeshes.size(); ++i )
            {
                // rules leaves out the undergrowth that descriptor has
                if ( descriptor.placementRules.layer( to_U32( i ) ) != rules.layer( to_U32( i ) ) )
                {
                    continue;
                }
                hash = _ID( descriptor.treeMeshes[i].c_str(), hash );
                const F32 values[] =
                {
                    descriptor.treeScales[i],
                    descriptor.treeDensities[i],
                    descriptor.treeRotations[i].x,
                    descriptor.treeRotations[i].y,
                    descriptor.treeRotations[i].z
                };
                for ( const F32 value : values )
                {
                    hash = (hash ^ std::bit_cast<U32>( value )) * prime_64_const;
                }
            }
            // Terrains on the default seed keep the hash, and so the cache files, they had before seeds existed
            if ( descriptor.placementSeed != 0u )
            {
                hash = (hash ^ descriptor.placementSeed) * prime_64_const;
            }
            // Terrains without placement rules keep it as well
            if ( rules._enabled )
            {
                hash = HashTreePlacementRules( rules, hash );
            }
            return hash;
        }

        [[nodiscard]] U64 MixPlacementImage( const std::shared_ptr<ImageTools::ImageData>& image, U64 hash )
        {
            if ( image == nullptr || image->layerCount() == 0u )
            {
                return (hash ^ 0u) * prime_64_const;
            }
            const ImageTools::LayerData* mip = image->imageLayers().front().getMip( 0u );
            if ( mip == nullptr || mip->data() == nullptr || mip->_size == 0u )
            {
                return (hash ^ 0u) * prime_64_const;
            }
            // Placement samples by width and height, so a re-laid-out map with the same bytes must miss
            hash = (hash ^ mip->_dimensions.width) * prime_64_const;
            hash = (hash ^ mip->_dimensions.height) * prime_64_const;
            hash = (hash ^ to_base( image->format() )) * prime_64_const;
            hash = (hash ^ to_base( image->dataType() )) * prime_64_const;
            return (hash ^ SourceIndex::HashBytes( static_cast<const U8*>( mip->data() ), mip->_size )) * prime_64_const;
        }

        // Bind placement identity to the loaded heightfield and density-map snapshots, not a later disk rehash
        [[nodiscard]] U64 PlacementSourceHash( const VegetationDescriptor& descriptor, const Terrain& terrain, const VegetationPlacementMaps& placementMaps )
        {
            U64 hash = _ID( "vegetation-placement-sources-v2" );
            hash = (hash ^ terrain._heightfieldContentHash) * prime_64_const;

            hash = MixPlacementImage( descriptor.treeMap, hash );
            for ( const GrassMapLayer& layer : descriptor.grassMaps )
            {
                hash = MixPlacementImage( layer._image, hash );
            }
            hash = HashPlacementExclusionMaps( placementMaps._exclusions, hash );
            // Terrains without a forest mask or rock maps keep the hash they had before those existed
            if ( placementMaps._forestMask != nullptr )
            {
                hash = MixPlacementImage( placementMaps._forestMask, hash );
            }
            return HashPlacementRockMaps( placementMaps._rocks, hash );
        }

        /// Adds to every texel of a terrain's fieldInOut what shareAt( colour ), in [0, 1], makes of the image there
        template<typename ShareAt>
        void AddImageShare( const ImageTools::ImageData& image, ScalarField& fieldInOut, ShareAt&& shareAt )
        {
            // Sample positions inside a texel, per axis
            constexpr std::array<F32, 2> taps{ 0.25f, 0.75f };
            constexpr F32 tapShare = 1.f / to_F32( taps.size() * taps.size() );

            const vec3<U16>& imageSize = image.dimensions( 0u, 0u );
            if ( imageSize.width == 0u || imageSize.height == 0u )
            {
                return;
            }
            for ( U16 y = 0u; y < fieldInOut.height(); ++y )
            {
                for ( U16 x = 0u; x < fieldInOut.width(); ++x )
                {
                    F32 share = 0.f;
                    for ( const F32 tapY : taps )
                    {
                        for ( const F32 tapX : taps )
                        {
                            share += shareAt( image.getColour( std::min( to_I32( (x + tapX) / fieldInOut.width() * imageSize.width ), imageSize.width - 1 ),
                                                               std::min( to_I32( (y + tapY) / fieldInOut.height() * imageSize.height ), imageSize.height - 1 ) ) );
                        }
                    }
                    fieldInOut.at( x, y ) += share * tapShare;
                }
            }
        }

        /// The painted share of forest at every texel of a terrain's fields: the strongest channel the mask selects
        [[nodiscard]] ScalarField SampleForestMask( const ImageTools::ImageData& image, const U8 channelMask, const U16 size )
        {
            ScalarField mask( size, size, 0.f );
            AddImageShare( image, mask, [channelMask]( const UColour4& colour ) { return to_F32( StrongestChannel( colour, channelMask ) ) / 255.f; } );
            return mask;
        }

        /// The painted share of rock at every texel of a terrain's fields. Without a map it is zero everywhere.
        [[nodiscard]] ScalarField SampleRockMaps( const std::span<const PlacementRockImage> rocks, const U16 size )
        {
            ScalarField share( size, size, 0.f );
            for ( const PlacementRockImage& rock : rocks )
            {
                AddImageShare( *rock._image, share, [channelMask = rock._channelMask]( const UColour4& colour ) { return PaintedShare( colour, channelMask ); } );
            }
            for ( F32& texel : share.texels() )
            {
                texel = std::min( texel, 1.f );
            }
            return share;
        }

        /// True when an exclusion source keeps this kind of vegetation off the ground at uv, a position over a terrain
        /// terrainSize metres across. Grass asks about the ground it stands on. A tree asks about all the ground
        /// within its trunk's clearance, and its crown is free to hang over excluded ground.
        [[nodiscard]] bool PlacementExcluded( const std::span<const PlacementExclusionMap> exclusionMaps, const float2 uv, const float2 terrainSize, const bool trees )
        {
            for ( const PlacementExclusionMap& map : exclusionMaps )
            {
                if ( !(trees ? map._trees : map._grass) )
                {
                    continue;
                }
                const ImageTools::ImageData& image = *map._image;
                const vec3<U16>& imageSize = image.dimensions( 0u, 0u );
                if ( ExcludedWithin( imageSize.width, imageSize.height, terrainSize, uv * terrainSize, trees ? map._trunkClearance : 0.f,
                                     [&image, &map]( const U16 x, const U16 y )
                                     {
                                         return ExclusionCovers( image.getColour( x, y ), map._channelMask, map._threshold );
                                     } ) )
                {
                    return true;
                }
            }
            return false;
        }

        [[nodiscard]] U64 GrassPlacementHash( const VegetationDescriptor& descriptor )
        {
            U64 hash = _ID( "mixed-grass-placements-v2" );
            for ( const GrassMapLayer& layer : descriptor.grassMaps )
            {
                if ( layer._image )
                {
                    hash = _ID( layer._image->fullPath().string().c_str(), hash );
                }
                hash = (hash ^ layer._channelMask) * prime_64_const;
            }

            const F32 values[] =
            {
                descriptor.grassScales.x,
                descriptor.grassScales.y,
                descriptor.grassScales.z,
                descriptor.grassScales.w
            };
            for ( const F32 value : values )
            {
                hash = (hash ^ std::bit_cast<U32>( value )) * prime_64_const;
            }
            // Terrains without clutter keep the hash, and so the caches, they had before clutter existed
            for ( const GrassClutterCard& card : descriptor.grassClutter )
            {
                hash = (hash ^ std::bit_cast<U32>( card._share )) * prime_64_const;
                hash = (hash ^ std::bit_cast<U32>( card._scale )) * prime_64_const;
                hash = (hash ^ std::bit_cast<U32>( card._patchSize )) * prime_64_const;
                hash = (hash ^ card._layer) * prime_64_const;
                // A flat card's clumps point along the ground's normal. Upright cards keep the hash they had before.
                if ( card._liesFlat )
                {
                    hash = (hash ^ _ID( "flat" )) * prime_64_const;
                }
            }
            // Terrains on the default placement and seed keep their hash too
            const GrassPlacementSettings& placement = descriptor.grassPlacement;
            const GrassPlacementSettings placementDefaults{};
            const F32 placementValues[] =
            {
                placement._jitter,
                placement._patchVariation,
                placement._clumpVariation,
                placement._leanDegrees,
                placement._density,
                // Only patches that vary read their size
                placement._patchVariation > 0.f ? placement._patchSize : placementDefaults._patchSize,
                // Only clumps that lean read their billboard's share of the lean
                placement._leanDegrees > 0.f ? descriptor.grassLeans.x : 1.f,
                placement._leanDegrees > 0.f ? descriptor.grassLeans.y : 1.f,
                placement._leanDegrees > 0.f ? descriptor.grassLeans.z : 1.f,
                placement._leanDegrees > 0.f ? descriptor.grassLeans.w : 1.f
            };
            const F32 defaultValues[] =
            {
                placementDefaults._jitter,
                placementDefaults._patchVariation,
                placementDefaults._clumpVariation,
                placementDefaults._leanDegrees,
                placementDefaults._density,
                placementDefaults._patchSize,
                1.f,
                1.f,
                1.f,
                1.f
            };
            if ( !std::ranges::equal( placementValues, defaultValues ) || descriptor.placementSeed != 0u )
            {
                for ( const F32 value : placementValues )
                {
                    hash = (hash ^ std::bit_cast<U32>( value )) * prime_64_const;
                }
                hash = (hash ^ descriptor.placementSeed) * prime_64_const;
            }

            // Terrains without placement rules keep their hash as well
            if ( descriptor.placementRules._enabled )
            {
                hash = HashGrassPlacementRules( descriptor.placementRules, hash );
                // Grass that answers to what the trees decide stands where they let it, so their identity is its own
                if ( descriptor.placementRules.grassFollowsTrees() && descriptor.parentTerrain != nullptr )
                {
                    hash = (hash ^ TreePlacementHash( descriptor, descriptor.placementRules.withoutUndergrowth(), descriptor.parentTerrain->descriptor() )) * prime_64_const;
                }
            }

            hash = (hash ^ descriptor.chunkSize) * prime_64_const;
            if ( descriptor.parentTerrain != nullptr )
            {
                const TerrainDescriptor& terrain = descriptor.parentTerrain->descriptor();
                hash = _ID( GetVariable( terrain, "descriptor" ).c_str(), hash );
                hash = _ID( GetVariable( terrain, "heightfield" ).c_str(), hash );
                hash = (hash ^ (to_U64( terrain._dimensions.x ) << 16 | terrain._dimensions.y)) * prime_64_const;
                hash = (hash ^ std::bit_cast<U32>( terrain._altitudeRange.x )) * prime_64_const;
                hash = (hash ^ std::bit_cast<U32>( terrain._altitudeRange.y )) * prime_64_const;
            }
            return hash;
        }

        template<typename Callback>
        void ForEachTreeNode( SceneGraphNode& node, Callback&& callback )
        {
            callback( node );

            const SceneGraphNode::ChildContainer& children = node.getChildren();
            SharedLock<SharedMutex> r_lock( children._lock );
            for ( U32 i = 0u; i < children._count; ++i )
            {
                ForEachTreeNode( *children._data[i], callback );
            }
        }

        template<typename Callback>
        void ForEachTreeRenderingComponent( SceneGraphNode& node, Callback&& callback )
        {
            ForEachTreeNode( node, [&callback]( SceneGraphNode& treeNode )
            {
                if ( RenderingComponent* component = treeNode.get<RenderingComponent>() )
                {
                    callback( *component );
                }
            } );
        }

        // The points of a chunk's placement pattern, in [-chunkSize, chunkSize] on both axes: where two families of rings
        // ringSpacing apart, centred off two of the pattern's corners, cross.
        //ref: http://mollyrocket.com/casey/stream_0016.html
        [[nodiscard]] vector<float2> PlacementPattern( const U32 chunkSize, const F32 ringSpacing, const I16 radiusSteps )
        {
            eastl::unordered_set<float2> pattern;
            pattern.reserve( to_size( SQUARED( chunkSize ) ) );

            const F32 extent = to_F32( chunkSize );
            const F32 posOffset = to_F32( chunkSize * 2u );

            float2 intersections[2]{};
            Util::Circle circleA{}, circleB{};
            circleA.center[0] = circleB.center[0] = -posOffset;
            circleA.center[1] = -posOffset;
            circleB.center[1] = posOffset;

            for ( I16 RadiusStepA = 0; RadiusStepA < radiusSteps; ++RadiusStepA )
            {
                const F32 Ar = g_ArBase + ringSpacing * to_F32( RadiusStepA );
                for ( I16 RadiusStepB = 0; RadiusStepB < radiusSteps; ++RadiusStepB )
                {
                    const F32 Br = g_BrBase + ringSpacing * to_F32( RadiusStepB );
                    circleA.radius = Ar + (RadiusStepB % 3 ? 0.0f : 0.3f * ringSpacing);
                    circleB.radius = Br + (RadiusStepA % 3 ? 0.0f : 0.3f * ringSpacing);
                    // Intersect circle Ac,UseAr and Bc,UseBr
                    if ( IntersectCircles( circleA, circleB, intersections ) )
                    {
                        // Add the resulting points if they are within the pattern bounds
                        for ( const float2 record : intersections )
                        {
                            if ( IS_IN_RANGE_EXCLUSIVE( record.x, -extent, extent ) &&
                                 IS_IN_RANGE_EXCLUSIVE( record.y, -extent, extent ) )
                            {
                                pattern.insert( record );
                            }
                        }
                    }
                }
            }

            // A point's place in the pattern picks its random draws, so the order must not follow the set's hashing
            vector<float2> points( pattern.begin(), pattern.end() );
            eastl::sort( points.begin(), points.end(), []( const float2 lhs, const float2 rhs ) noexcept
            {
                return lhs.y != rhs.y ? lhs.y < rhs.y : lhs.x < rhs.x;
            } );
            return points;
        }

        /// Takes a tree's own crown out of closure, the share of neighbourhood square metres that lie under crowns
        [[nodiscard]] F32 NeighbourShade( const F32 closure, const F32 crownRadius, const F32 neighbourhood ) noexcept
        {
            const F32 own = std::min( M_PI_f * crownRadius * crownRadius / neighbourhood, 1.f );
            return CLAMPED_01( ( closure - own ) / std::max( 1.f - own, EPSILON_F32 ) );
        }

        [[nodiscard]] ShaderBuffer_uptr CreateInstanceBuffer( GFXDevice& gfx, const std::string_view name, const U32 instanceCount )
        {
            ShaderBufferDescriptor descriptor = {};
            descriptor._name            = name;
            descriptor._elementSize     = sizeof( VegetationData );
            descriptor._elementCount    = instanceCount;
            descriptor._usageType       = BufferUsageType::UNBOUND_BUFFER;
            descriptor._updateFrequency = BufferUpdateFrequency::OCCASIONAL;
            return gfx.newShaderBuffer( descriptor );
        }

        [[nodiscard]] ShaderBuffer_uptr CreateVisibleCountBuffer( GFXDevice& gfx, const std::string_view name, const size_t countCount )
        {
            vector<U32> zeroCounts( countCount, 0u );
            ShaderBufferDescriptor descriptor = {};
            descriptor._name            = name;
            descriptor._elementSize     = sizeof( U32 );
            descriptor._elementCount    = to_U32( countCount );
            descriptor._usageType       = BufferUsageType::UNBOUND_BUFFER;
            descriptor._updateFrequency = BufferUpdateFrequency::OCCASIONAL;
            descriptor._initialData     = { zeroCounts.data(), zeroCounts.size() * sizeof( U32 ) };
            return gfx.newShaderBuffer( descriptor );
        }
    }

    vector<float2> GrassPlacementPattern( const U32 chunkSize, const F32 density )
    {
        // The points' count over the same ground grows with the square of how closely the rings are packed. Closer rings
        // need more steps to reach across the same pattern.
        const F32 ringPacking = std::sqrt( std::clamp( density, Config::Vegetation::GRASS_MIN_DENSITY, Config::Vegetation::GRASS_MAX_DENSITY ) );
        return PlacementPattern( chunkSize,
                                 g_distanceRingsBaseGrass * g_PointRadiusBaseGrass / ringPacking,
                                 to_I16( std::ceil( g_maxRadiusSteps * std::max( ringPacking, 1.f ) ) ) );
    }

    vector<float2> TreePlacementPattern( const U32 chunkSize )
    {
        return PlacementPattern( chunkSize, g_distanceRingsBaseTrees * g_PointRadiusBaseTrees, g_maxRadiusSteps );
    }

    namespace
    {
        [[nodiscard]] string GrassCacheFileName( const char* terrainName, const char* vegetationName, const U32 chunkID, const U64 placementHash )
        {
            return Util::StringFormat( "{}_{}_grass_{}_{:016x}.cache", terrainName, vegetationName, chunkID, placementHash );
        }

        [[nodiscard]] string TreeCacheFileName( const char* terrainName, const char* vegetationName, const U32 chunkID, const U64 placementHash )
        {
            return Util::StringFormat( "{}_{}_trees_{}_mix7_{:016x}.cache", terrainName, vegetationName, chunkID, placementHash );
        }
    }

    U64 HashPlacementExclusionMaps( const std::span<const PlacementExclusionMap> maps, U64 hash )
    {
        for ( const PlacementExclusionMap& map : maps )
        {
            // A rule hash names only its own vegetation's maps, so the kinds a picture keeps out are hashed with it
            const U32 kinds = (map._trees ? 1u : 0u) | (map._grass ? 2u : 0u);
            hash = (hash ^ (to_U32( map._source + 1u ) << 2u | kinds)) * prime_64_const;
            hash = MixPlacementImage( map._image, hash );
        }
        return hash;
    }

    U64 HashPlacementRockMaps( const std::span<const PlacementRockImage> maps, U64 hash )
    {
        for ( const PlacementRockImage& map : maps )
        {
            hash = (_ID( "rock", hash ) ^ (map._source + 1u)) * prime_64_const;
            hash = MixPlacementImage( map._image, hash );
        }
        return hash;
    }

    U64 VegetationGrassPlacementHash( const VegetationDescriptor& descriptor )
    {
        return GrassPlacementHash( descriptor );
    }

    bool VegetationGrassCachesUsable( const VegetationPlacementRules& rules, const bool treesPlaced ) noexcept
    {
        return treesPlaced || (rules.grassFields() & PlacementFieldBit( PlacementField::CANOPY )) == 0u;
    }

    vector<U8> BakeGrassCoverage( const std::span<const GrassMapLayer> grassMaps, const U16 size )
    {
        // Sample positions inside a texel, per axis
        constexpr std::array<F32, 2> taps{ 0.25f, 0.75f };
        constexpr U32 tapCount = to_U32( taps.size() * taps.size() );

        vector<U8> coverage( to_size( size ) * size, 0u );
        const size_t layerCount = std::min( grassMaps.size(), to_size( MAX_GRASS_MAP_LAYERS ) );
        std::array<GrassPlacementSample, MAX_GRASS_MAP_LAYERS> samples{};
        for ( U16 y = 0u; y < size; ++y )
        {
            for ( U16 x = 0u; x < size; ++x )
            {
                U32 covered = 0u;
                for ( const F32 tapY : taps )
                {
                    for ( const F32 tapX : taps )
                    {
                        for ( size_t i = 0u; i < layerCount; ++i )
                        {
                            const ImageTools::ImageData& image = *grassMaps[i]._image;
                            const vec3<U16>& imageSize = image.dimensions( 0u, 0u );
                            samples[i]._colour = image.getColour( std::min( to_I32( (x + tapX) / size * imageSize.width ), imageSize.width - 1 ),
                                                                  std::min( to_I32( (y + tapY) / size * imageSize.height ), imageSize.height - 1 ) );
                            samples[i]._channelMask = grassMaps[i]._channelMask;
                        }
                        if ( GrassPlacementCovers( { samples.data(), layerCount } ) )
                        {
                            ++covered;
                        }
                    }
                }
                coverage[to_size( y ) * size + x] = to_U8( covered * 255u / tapCount );
            }
        }
        return coverage;
    }

    Vegetation::Vegetation( const ResourceDescriptor<Vegetation>& descriptor )
        : SceneNode( descriptor,
                     GetSceneNodeType<Vegetation>(),
                     to_base( ComponentType::TRANSFORM ) | to_base( ComponentType::BOUNDS ) | to_base( ComponentType::RENDERING ) )
        , _descriptor( descriptor._propertyDescriptor )
    {
        DIVIDE_ASSERT( _descriptor.treeMeshes.size() <= MAX_VEGETATION_TREE_MESHES );
        _treeMeshNames.insert( cend( _treeMeshNames ), 
                                       cbegin( descriptor._propertyDescriptor.treeMeshes ), 
                                       cend( descriptor._propertyDescriptor.treeMeshes ) );

        // A terrain whose tree map cannot be read arrives without tree meshes
        DIVIDE_ASSERT( _descriptor.treeMeshes.empty() || (_descriptor.treeMap != nullptr && !_descriptor.treeMap->imageLayers().empty()) );
        for ( const GrassMapLayer& layer : _descriptor.grassMaps )
        {
            DIVIDE_ASSERT( layer._image != nullptr && !layer._image->imageLayers().empty() );
        }

        _cameraPush = _descriptor.grassCameraPush;
        _grassLayerBend = BuildGrassLayerBends( { _descriptor.grassClutter.data(), _descriptor.grassClutter.size() } );
        _grassLayerHeight = BuildGrassLayerHeights( _descriptor.grassHeightScales, { _descriptor.grassClutter.data(), _descriptor.grassClutter.size() } );
        _grassLayerSheen = BuildGrassLayerSheenData( _descriptor.grassSheen );
        _grassSheenEnabled = GrassSheenEnabled( _descriptor.grassSheen );
        _grassFlatLayers = GrassFlatLayerMask( { _descriptor.grassClutter.data(), _descriptor.grassClutter.size() } );
        setBounds( _descriptor.parentTerrain->getBounds() );

        renderState().addToDrawExclusionMask( RenderStage::SHADOW );
        // Because we span an entire terrain chunk, LoD calculation will always be off unless we use the closest possible point to the camera
        renderState().useBoundsCenterForLoD( false );
        renderState().lod0OnCollision( true );
        _grassExtents.w = _grassExtents.xyz.length();

        CachedResource::setState( ResourceState::RES_LOADING );
    }

    Vegetation::~Vegetation()
    {
    }

    bool Vegetation::unload()
    {
        Console::printfn( LOCALE_STR( "UNLOAD_VEGETATION_BEGIN" ), resourceName().c_str() );

        WAIT_FOR_CONDITION_TIMEOUT( getState() != ResourceState::RES_LOADING, Time::Milliseconds( 3000 ) );

        DIVIDE_ASSERT( getState() != ResourceState::RES_LOADING );
        for ( TreeMaterial& material : _treeMaterials )
        {
            DestroyResource( material._variant );
        }
        _treeMaterials.clear();
        DestroyResource( _mossMaps );
        DestroyResource( _skyOpennessMap );

        for ( Handle<Mesh>& mesh : _treeMeshes )
        {
            DestroyResource( mesh );
        }
        _treeMeshes.clear();

        DestroyResource( _vegetationMaterial );
        DestroyResource( _cullShaderGrass );
        DestroyResource( _cullShaderTrees );
        DestroyResource( _occlusionShaderGrass );
        DestroyResource( _occlusionShaderTrees );

        _treeData.reset();
        _treeDrawData.reset();
        _treeVisibleCounts.reset();
        _grassData.reset();
        _grassDrawData.reset();
        _grassVisibleCounts.reset();
        _grassChunkBases.clear();
        _treeChunkBases.clear();
        _buffer.reset();

        Console::printfn( LOCALE_STR( "UNLOAD_VEGETATION_END" ) );

        return SceneNode::unload();
    }

    bool Vegetation::load( PlatformContext& context )
    {
        // Make sure this is ONLY CALLED FROM THE MAIN LOADING THREAD. All instances should call this in a serialized fashion
        DIVIDE_ASSERT( _buffer == nullptr );

        registerEditorComponent( context );
        DIVIDE_ASSERT( _editorComponent != nullptr );
        EditorComponentField visDistanceGrassField = {};
        visDistanceGrassField._name = "Grass Draw distance";
        visDistanceGrassField._data = &_grassDistance;
        visDistanceGrassField._type = EditorComponentFieldType::PUSH_TYPE;
        visDistanceGrassField._readOnly = true;
        visDistanceGrassField._basicType = PushConstantType::FLOAT;
        _editorComponent->registerField( MOV( visDistanceGrassField ) );

        EditorComponentField visDistanceTreesField = {};
        visDistanceTreesField._name = "Tree Draw Instance";
        visDistanceTreesField._data = &_treeDistance;
        visDistanceTreesField._type = EditorComponentFieldType::PUSH_TYPE;
        visDistanceTreesField._readOnly = true;
        visDistanceTreesField._basicType = PushConstantType::FLOAT;
        _editorComponent->registerField( MOV( visDistanceTreesField ) );

        EditorComponentField windAnimationField = {};
        windAnimationField._name = "Wind animation";
        windAnimationField._tooltip = "Disabling wind compiles it out of the grass and tree shaders and keeps their shadows static.";
        windAnimationField._data = &_windAnimation;
        windAnimationField._type = EditorComponentFieldType::SWITCH_TYPE;
        windAnimationField._basicType = PushConstantType::BOOL;
        windAnimationField._readOnly = false;
        windAnimationField._serialise = false;
        _editorComponent->registerField( MOV( windAnimationField ) );

        EditorComponentField cameraPushField = {};
        cameraPushField._name = "Camera grass push";
        cameraPushField._tooltip = "Bends nearby grass away from the active camera, in the editor or the player, as it moves through vegetation.";
        cameraPushField._data = &_cameraPush._enabled;
        cameraPushField._type = EditorComponentFieldType::SWITCH_TYPE;
        cameraPushField._basicType = PushConstantType::BOOL;
        cameraPushField._readOnly = false;
        cameraPushField._serialise = false;
        _editorComponent->registerField( MOV( cameraPushField ) );

        const auto registerPushSlider = [this]( const char* name, const char* tooltip, F32* value, const F32 minValue, const F32 maxValue, const F32 step )
        {
            EditorComponentField field = {};
            field._name = name;
            field._tooltip = tooltip;
            field._data = value;
            field._type = EditorComponentFieldType::SLIDER_TYPE;
            field._basicType = PushConstantType::FLOAT;
            field._basicTypeSize = PushConstantSize::DWORD;
            field._readOnly = false;
            field._serialise = false;
            field._range = { minValue, maxValue };
            field._step = step;
            _editorComponent->registerField( MOV( field ) );
        };

        registerPushSlider( "Camera push radius", "Horizontal distance from the camera, in metres, at which grass still bends.",
                            &_cameraPush._radius, 0.05f, 10.0f, 0.05f );
        registerPushSlider( "Camera push bend angle", "How far the blade tips lean over next to the camera, in degrees from upright.",
                            &_cameraPush._bendAngle, 0.0f, GrassCameraPushSettings::MAX_BEND_ANGLE, 1.0f );
        registerPushSlider( "Camera push height", "Camera height above the blade root, in metres, at which the bend fades to zero.",
                            &_cameraPush._height, 0.5f, 20.0f, 0.1f );
        registerPushSlider( "Camera push spring frequency", "Oscillations per second of grass the camera has let go of.",
                            &_cameraPush._springFrequency, GrassCameraPushSettings::MIN_SPRING_FREQUENCY, GrassCameraPushSettings::MAX_SPRING_FREQUENCY, 0.05f );
        registerPushSlider( "Camera push spring damping", "Damping ratio of released grass. Low values wobble for longer.",
                            &_cameraPush._springDamping, GrassCameraPushSettings::MIN_SPRING_DAMPING, GrassCameraPushSettings::MAX_SPRING_DAMPING, 0.01f );

        _lodPartitions.fill( 0u );

        constexpr F32 offsetBottom0 = 0.20f;
        constexpr F32 offsetBottom1 = 0.10f;

        const mat4<F32> transform[] =
        {
            mat4<F32>
            {
                float3( -offsetBottom0, 0.f, -offsetBottom0 ),
                VECTOR3_UNIT,
                quatf( Angle::to_RADIANS(vec3<Angle::DEGREES_F>(25.f, 0.f, 0.f)))
            },

            mat4<F32>
            {
                float3( -offsetBottom1, 0.f, offsetBottom1 ),
                float3( 0.85f ),
                quatf(Angle::to_RADIANS(vec3<Angle::DEGREES_F>(-12.5f,  0.f, 0.f))) * //Pitch
                quatf(Angle::to_RADIANS(vec3<Angle::DEGREES_F>(   0.f, 35.f, 0.f)))  //Yaw
            },

            mat4<F32>
            {
                float3( offsetBottom0, 0.f, -offsetBottom1 ),
                float3( 1.1f ),
                quatf(Angle::to_RADIANS(vec3<Angle::DEGREES_F>(30.f,   0.f, 0.f))) * //Pitch
                quatf(Angle::to_RADIANS(vec3<Angle::DEGREES_F>( 0.f, -75.f, 0.f)))  //Yaw
            },

            mat4<F32>
            {
                float3( offsetBottom1 * 2, 0.f, offsetBottom1 ),
                float3( 0.9f ),
                quatf(Angle::to_RADIANS(vec3<Angle::DEGREES_F>(-25.f,    0.f, 0.f))) * //Pitch
                quatf(Angle::to_RADIANS(vec3<Angle::DEGREES_F>(  0.f, -125.f, 0.f)))  //Yaw
            },

            mat4<F32>
            {
                float3( -offsetBottom1 * 2, 0.f, -offsetBottom1 * 2 ),
                float3( 1.2f ),
                quatf(Angle::to_RADIANS(vec3<Angle::DEGREES_F>(5.f,    0.f, 0.f))) * //Pitch
                quatf(Angle::to_RADIANS(vec3<Angle::DEGREES_F>(0.f, -225.f, 0.f)))  //Yaw
            },

            mat4<F32>
            {
                float3( offsetBottom0, 0.f, offsetBottom1 * 2 ),
                float3( 0.75f ),
                quatf(Angle::to_RADIANS(vec3<Angle::DEGREES_F>(-15.f,   0.f, 0.f))) * //Pitch
                quatf(Angle::to_RADIANS(vec3<Angle::DEGREES_F>(  0.f, 305.f, 0.f)))  //Yaw
            }
        };

        // Straight feet cross in sharp zigzags when seen from above, so every card's foot wanders its own way
        constexpr std::array<GrassCardCurve, std::size( transform )> cardCurves
        {
            GrassCardCurve{  0.16f,  0.24f },
            GrassCardCurve{ -0.22f, -0.22f },
            GrassCardCurve{  0.12f,  0.26f },
            GrassCardCurve{ -0.20f,  0.22f },
            GrassCardCurve{  0.24f, -0.26f },
            GrassCardCurve{ -0.14f,  0.24f }
        };

        // Each card is a grid of rows and columns, so the wind can bend it from a still root and move the blades across it
        // apart. The texture's V is the row's fraction up the card, which grass.glsl bends by.
        constexpr U8 cardRows = g_grassCardRows;
        constexpr U8 cardColumns = g_grassCardColumns;
        constexpr U8 rowVertices = cardColumns + 1u;
        // Rows and columns each LoD partition steps over. The first two draw their cards alike, so a card that stays keeps its
        // shape when the LoD changes. The last draws each card as one straight quad from root to tip. A whole chunk switches
        // to it at once, by the scene's LoD thresholds, so its nearest clumps can still sway.
        constexpr std::array<U8, 3> partitionRowSteps{ 1u, 1u, cardRows };
        constexpr std::array<U8, 3> partitionColumnSteps{ 1u, 1u, cardColumns };
        constexpr U16 cardVertices = (cardRows + 1u) * rowVertices;
        constexpr U8 billboardsPlaneCount = to_U8( std::size( transform ) );

        vector<float3> vertices{};
        vector<float3> tangents{};
        vector<float2> texCoords{};
        vertices.reserve( billboardsPlaneCount * cardVertices );
        tangents.reserve( billboardsPlaneCount * cardVertices );
        texCoords.reserve( billboardsPlaneCount * cardVertices );
        for ( U8 i = 0u; i < billboardsPlaneCount; ++i )
        {
            // Every card's normal faces up. Its tangent runs along the card, which grass.glsl rounds and tilts the normal towards.
            const float3 cardTangent = Normalized( float3( transform[i] * float4( 1.f, 0.f, 0.f, 0.f ) ) );
            DIVIDE_ASSERT( (i == 0u) == (cardTangent.x >= g_grassFlatCardMinTangentX), "Only the first grass card may run along the clump's x axis" );
            const float3 curveDirection = Normalized( float3( -cardTangent.z, 0.f, cardTangent.x ) );
            for ( U8 row = 0u; row <= cardRows; ++row )
            {
                const F32 cardFraction = to_F32( row ) / cardRows;
                for ( U8 column = 0u; column <= cardColumns; ++column )
                {
                    const F32 across = to_F32( column ) / cardColumns;
                    tangents.push_back( cardTangent );
                    const F32 side = 2.f * across - 1.f;
                    const float3 flatPosition( transform[i] * float4( side, cardFraction, 0.f, 1.f ) );
                    vertices.push_back( flatPosition + curveDirection * GrassCardOffset( cardCurves[i], side ) );
                    texCoords.emplace_back( across, cardFraction );
                }
            }
        }
        for ( const float3& vertex : vertices )
        {
            _grassExtents.w = std::max( _grassExtents.w, vertex.length() );
        }
        // Cards drawn taller than their clump's scale reach further, which the cull sphere and the bounds must hold.
        // Lower cards stay inside the unscaled extents.
        const F32 heightReach = GrassLayerHeightReach( _grassLayerHeight, _grassFlatLayers );
        _grassExtents.y *= heightReach;
        _grassExtents.w *= heightReach;
        // Flat cards lie around their root, and the cull sphere sits half a clump above it, so it reaches that much further
        const F32 flatReach = GrassFlatCardReach( { _descriptor.grassClutter.data(), _descriptor.grassClutter.size() } );
        if ( flatReach > 0.f )
        {
            _grassExtents.w = std::max( _grassExtents.w, flatReach + 0.5f * _grassExtents.y );
        }

        _buffer = context.gfx().newVB(VertexBuffer::Descriptor{ ._name = "Vegetation" });
        _buffer->setVertexCount( vertices.size() );
        for ( U32 i = 0u; i < to_U32( vertices.size() ); ++i )
        {
            _buffer->modifyPositionValue( i, vertices[i] );
            _buffer->modifyNormalValue( i, WORLD_Y_AXIS );
            _buffer->modifyTangentValue( i, tangents[i] );
            _buffer->modifyTexCoordValue( i, texCoords[i].s, texCoords[i].t );
        }

        // One strip from root to tip for every column drawn
        const auto addPlanes = [&]( const U8 count, const U8 rowStep, const U8 columnStep )
        {
            bool firstStrip = true;
            for ( U8 i = 0u; i < count; ++i )
            {
                for ( U8 column = 0u; column < cardColumns; column += columnStep )
                {
                    if ( !firstStrip )
                    {
                        _buffer->addRestartIndex();
                    }
                    firstStrip = false;
                    for ( U8 row = 0u; row <= cardRows; row += rowStep )
                    {
                        const U32 rowStart = to_U32( i ) * cardVertices + to_U32( row ) * rowVertices + column;
                        _buffer->addIndex( rowStart );
                        _buffer->addIndex( rowStart + columnStep );
                    }
                }
            }
        };

        static_assert( partitionRowSteps.size() == std::tuple_size_v<decltype( _lodPartitions )> );
        for ( U8 i = 0; i < _lodPartitions.size(); ++i )
        {
            addPlanes( to_U8( billboardsPlaneCount / (i + 1) ), partitionRowSteps[i], partitionColumnSteps[i] );
            _lodPartitions[i] = _buffer->partitionBuffer();
        }

        _grassPositions = GrassPlacementPattern( _descriptor.chunkSize, _descriptor.grassPlacement._density );
        const bool ruledTrees = _descriptor.placementRules._enabled;
        if ( !ruledTrees )
        {
            _treePositions = TreePlacementPattern( _descriptor.chunkSize );
        }

        _maxGrassInstances = to_U32(_grassPositions.size());
        _maxTreeInstances  = ruledTrees ? TreeLatticeCapacity( to_F32( _descriptor.chunkSize ), _descriptor.placementRules._treeLayout._cellSize )
                                        : to_U32(_treePositions.size());
        if ( _descriptor.placementRules.growsUndergrowth() )
        {
            _maxTreeInstances += TreeLatticeCapacity( to_F32( _descriptor.chunkSize ), _descriptor.placementRules._undergrowthLayout._cellSize );
        }

        if ( _maxTreeInstances == 0u && _maxGrassInstances == 0u )
        {
            return SceneNode::load( context );
        }

        _maxGrassInstances = ((_maxGrassInstances + WORK_GROUP_SIZE - 1u) / WORK_GROUP_SIZE) * WORK_GROUP_SIZE;
        _maxTreeInstances  = ((_maxTreeInstances  + WORK_GROUP_SIZE - 1u) / WORK_GROUP_SIZE) * WORK_GROUP_SIZE;

        // The buffers wait for allocateInstanceBuffers: their size is what the chunks place

        std::atomic_uint loadTasks = 0u;

        if ( context.config().debug.renderFilter.treeInstances && _maxTreeInstances > 0u )
        {
            for ( size_t meshIndex = 0u; meshIndex < _treeMeshNames.size(); ++meshIndex )
            {
                if ( _descriptor.treeDensities[meshIndex] <= 0.f )
                {
                    continue;
                }
                const auto& meshName = _treeMeshNames[meshIndex];
                if ( eastl::any_of( cbegin( _treeMeshes ), cend( _treeMeshes ),
                                    [&meshName]( const Handle<Mesh> mesh )
                                    {
                                        return Get( mesh )->assetName() == meshName;
                                    } ) )
                {
                    continue;
                }

                ResourceDescriptor<Mesh> model( "Tree" );
                model.assetLocation( Paths::g_modelsLocation );
                model.flag( true );
                model.waitForReady( true );
                model.assetName( meshName );
                Handle<Mesh> mesh = CreateResource( model );
                if ( mesh == INVALID_HANDLE<Mesh> || Get( mesh ) == nullptr ||
                     Get( mesh )->getState() != ResourceState::RES_LOADED ||
                     Get( mesh )->geometryBuffer() == nullptr )
                {
                    Console::errorfn( LOCALE_STR( "ERROR_VEGETATION_TREE_MESH_LOAD" ), meshName.c_str() );
                    return false;
                }

                _treeMeshes.push_back( mesh );
            }
        }


        // A node owns its material so editor toggles and shader defines stay local to it.
        const string materialName = Util::StringFormat( "grassMaterial_{}", getGUID() );
        ResourceDescriptor<Material> vegetationMaterial( materialName );
        _vegetationMaterial = CreateResource( vegetationMaterial );
        {
            ResourcePtr<Material> matPtr = Get( _vegetationMaterial );
            matPtr->properties().shadingMode( ShadingMode::PBR_MR );
            matPtr->properties().baseColour( DefaultColours::WHITE );
            matPtr->properties().roughness( 0.9f );
            matPtr->properties().metallic( 0.02f );
            matPtr->properties().doubleSided( true );
            matPtr->properties().alphaTested( true );
            matPtr->properties().isStatic( false );
            matPtr->properties().isInstanced( true );
            matPtr->setPipelineLayout( PrimitiveTopology::TRIANGLE_STRIP, _buffer->generateAttributeMap() );

            SamplerDescriptor grassSampler = {};
            grassSampler._wrapU = TextureWrap::CLAMP_TO_EDGE;
            grassSampler._wrapV = TextureWrap::CLAMP_TO_EDGE;
            grassSampler._wrapW = TextureWrap::CLAMP_TO_EDGE;
            grassSampler._anisotropyLevel = 8u;

            const ResourcePath billboardLocation{ GetVariable( _descriptor.parentTerrain->descriptor(), "vegetationTextureLocation" ) };
            ResourceDescriptor<Texture> vegetationBillboards( "Vegetation Billboards" );
            vegetationBillboards.assetLocation( billboardLocation );
            vegetationBillboards.assetName(_descriptor.billboardTextureArray );
            vegetationBillboards.waitForReady( false );
            TextureDescriptor& grassTexDescriptor = vegetationBillboards._propertyDescriptor;
            grassTexDescriptor._texType = TextureType::TEXTURE_2D_ARRAY;
            grassTexDescriptor._packing = GFXImagePacking::NORMALIZED_SRGB;
            Handle<Texture> grassBillboardArray = CreateResource( vegetationBillboards, loadTasks );
            SamplerDescriptor grassPictureSampler = grassSampler;
            if ( _descriptor.grassGroundBlend._footLift > 0.f )
            {
                // A lifted picture leaves nothing to draw below it
                grassPictureSampler._wrapV = TextureWrap::CLAMP_TO_BORDER;
                grassPictureSampler._borderColour = TextureBorderColour::TRANSPARENT_BLACK_F32;
            }
            matPtr->setTexture( TextureSlot::UNIT0, grassBillboardArray, grassPictureSampler, TextureOperation::REPLACE, true );

            // The surface maps share the albedo array's layers. grass.glsl reads them itself, so the material's bump method stays off.
            const auto bindSurfaceMaps = [&billboardLocation, &grassSampler, &loadTasks, &matPtr]( const TextureSlot slot, const char* name, const string& maps, const bool isNormalMap )
            {
                ResourceDescriptor<Texture> surfaceMaps( name );
                surfaceMaps.assetLocation( billboardLocation );
                surfaceMaps.assetName( maps );
                surfaceMaps.waitForReady( false );
                TextureDescriptor& surfaceDescriptor = surfaceMaps._propertyDescriptor;
                surfaceDescriptor._texType = TextureType::TEXTURE_2D_ARRAY;
                surfaceDescriptor._textureOptions._alphaChannelTransparency = false;
                surfaceDescriptor._textureOptions._isNormalMap = isNormalMap;
                const Handle<Texture> texture = CreateResource( surfaceMaps, loadTasks );
                return texture != INVALID_HANDLE<Texture> && matPtr->setTexture( slot, texture, grassSampler, TextureOperation::NONE, true );
            };
            if ( !_descriptor.billboardNormalArray.empty() &&
                 !bindSurfaceMaps( TextureSlot::NORMALMAP, "Vegetation Billboard Normals", _descriptor.billboardNormalArray, true ) )
            {
                Console::warnfn( LOCALE_STR( "WARN_VEGETATION_CANNOT_BIND_BILLBOARD_NORMAL_MAPS" ), _descriptor.name.c_str() );
            }
            if ( !_descriptor.billboardORMArray.empty() )
            {
                if ( bindSurfaceMaps( TextureSlot::METALNESS, "Vegetation Billboard ORM", _descriptor.billboardORMArray, false ) )
                {
                    // The map's roughness and metalness scale the material's factors
                    matPtr->properties().roughness( 1.f );
                }
                else
                {
                    Console::warnfn( LOCALE_STR( "WARN_VEGETATION_CANNOT_BIND_BILLBOARD_ORM_MAPS" ), _descriptor.name.c_str() );
                }
            }

            // The foot of every card fades into the terrain's ground colour. Without the map the cards keep their own colour.
            if ( _descriptor.parentTerrain->groundColourMap() != INVALID_HANDLE<Texture> )
            {
                // The material owns a reference of its own
                Handle<Texture> groundColourMap = GetResourceRef( _descriptor.parentTerrain->groundColourMap() );
                SamplerDescriptor groundSampler = {};
                groundSampler._wrapU = TextureWrap::CLAMP_TO_EDGE;
                groundSampler._wrapV = TextureWrap::CLAMP_TO_EDGE;
                groundSampler._wrapW = TextureWrap::CLAMP_TO_EDGE;
                groundSampler._mipSampling = TextureMipSampling::NONE;
                groundSampler._anisotropyLevel = 0u;
                if ( !matPtr->setTexture( TextureSlot::UNIT1, groundColourMap, groundSampler, TextureOperation::NONE, true ) )
                {
                    DestroyResource( groundColourMap );
                    Console::warnfn( LOCALE_STR( "WARN_VEGETATION_CANNOT_BIND_GROUND_COLOUR_MAP" ), _descriptor.name.c_str() );
                }
            }
        }

        loadMossMaps( loadTasks );

        // Where grass is too far away to be drawn, the terrain shows its colour instead
        const GrassGroundBlendSettings& groundBlend = _descriptor.grassGroundBlend;
        if ( groundBlend._tintStrength > 0.f )
        {
            const vector<U8> coverage = BakeGrassCoverage( _descriptor.grassMaps, Config::Terrain::COVERAGE_TINT_MAP_SIZE );
            TerrainCoverageTint tint{};
            tint._coverage = coverage;
            tint._label    = LOCALE_TEXT( "VEGETATION_GRASS_COVERAGE" );
            tint._colour   = groundBlend._tintColour;
            tint._strength = groundBlend._tintStrength;
            tint._size     = Config::Terrain::COVERAGE_TINT_MAP_SIZE;
            if ( !_descriptor.parentTerrain->coverageTint( tint ) )
            {
                Console::warnfn( LOCALE_STR( "WARN_VEGETATION_CANNOT_TINT_TERRAIN" ), _descriptor.name.c_str() );
            }
        }

        ShaderModuleDescriptor compModule = {};
        compModule._moduleType = ShaderType::COMPUTE;
        compModule._sourceFile = "instanceCullVegetation.glsl";
        compModule._defines.emplace_back( Util::StringFormat( "WORK_GROUP_SIZE {}", FitComputeWorkgroup1D( GFXDevice::GetDeviceInformation(), CULL_WORK_GROUP_SIZE, WORK_GROUP_SIZE ) ) );
        compModule._defines.emplace_back( Util::StringFormat( "MAX_TREE_INSTANCES {}", _maxTreeInstances ) );
        compModule._defines.emplace_back( Util::StringFormat( "MAX_GRASS_INSTANCES {}", _maxGrassInstances ) );
        

        ResourceDescriptor<ShaderProgram> instanceCullShaderGrass( "instanceCullVegetation_Grass" );
        instanceCullShaderGrass.waitForReady( false );
        ShaderProgramDescriptor& shaderCompDescriptorGrass = instanceCullShaderGrass._propertyDescriptor;
        shaderCompDescriptorGrass._modules.push_back( compModule );

        _cullShaderGrass = CreateResource( instanceCullShaderGrass, loadTasks );

        ResourceDescriptor<ShaderProgram> occlusionGrass( "occludeVegetation_Grass" );
        occlusionGrass.waitForReady( false );
        occlusionGrass._propertyDescriptor._modules.push_back( compModule );
        occlusionGrass._propertyDescriptor._modules.back()._defines.emplace_back( "OCCLUSION_PASS" );
        _occlusionShaderGrass = CreateResource( occlusionGrass, loadTasks );

        compModule._defines.emplace_back( "CULL_TREES" );
        compModule._defines.emplace_back( Util::StringFormat( "MAX_VEGETATION_TREE_MESHES {}", MAX_VEGETATION_TREE_MESHES ) );
        compModule._defines.emplace_back( Util::StringFormat( "TREE_RANGE_VECTORS {}", TREE_RANGE_VECTORS ) );
        ResourceDescriptor<ShaderProgram> instanceCullShaderTrees( "instanceCullVegetation_Trees" );
        instanceCullShaderTrees.waitForReady( false );
        ShaderProgramDescriptor& shaderCompDescriptorTrees = instanceCullShaderTrees._propertyDescriptor;
        shaderCompDescriptorTrees._modules.push_back( compModule );
        _cullShaderTrees = CreateResource( instanceCullShaderTrees, loadTasks );

        ResourceDescriptor<ShaderProgram> occlusionTrees( "occludeVegetation_Trees" );
        occlusionTrees.waitForReady( false );
        occlusionTrees._propertyDescriptor._modules.push_back( compModule );
        occlusionTrees._propertyDescriptor._modules.back()._defines.emplace_back( "OCCLUSION_PASS" );
        _occlusionShaderTrees = CreateResource( occlusionTrees, loadTasks );

        WAIT_FOR_CONDITION( loadTasks.load() == 0u );

        PipelineDescriptor pipeDesc;
        pipeDesc._primitiveTopology = PrimitiveTopology::COMPUTE;
        pipeDesc._shaderProgramHandle = _cullShaderGrass;
        _cullPipelineGrass = context.gfx().newPipeline( pipeDesc );
        pipeDesc._shaderProgramHandle = _cullShaderTrees;
        _cullPipelineTrees = context.gfx().newPipeline( pipeDesc );
        pipeDesc._shaderProgramHandle = _occlusionShaderGrass;
        _occlusionPipelineGrass = context.gfx().newPipeline( pipeDesc );
        pipeDesc._shaderProgramHandle = _occlusionShaderTrees;
        _occlusionPipelineTrees = context.gfx().newPipeline( pipeDesc );

        Get( _vegetationMaterial )->computeShaderCBK( [grassInstances = _maxGrassInstances, grassSheen = _grassSheenEnabled, flatLayers = _grassFlatLayers]( [[maybe_unused]] Material* material, const RenderStagePass stagePass )
        {
            ShaderProgramDescriptor shaderDescriptor = {};
            shaderDescriptor._modules.emplace_back( ShaderType::VERTEX, "grass.glsl" );
            shaderDescriptor._globalDefines.emplace_back( "ENABLE_TBN" );
            shaderDescriptor._globalDefines.emplace_back( Util::StringFormat( "MAX_GRASS_INSTANCES {}", grassInstances ) );
            shaderDescriptor._globalDefines.emplace_back( Util::StringFormat( "GRASS_CARD_SEGMENTS {}", g_grassCardSegments ) );
            shaderDescriptor._globalDefines.emplace_back( Util::StringFormat( "GRASS_CARD_COLUMNS {}", g_grassCardColumns ) );
            shaderDescriptor._globalDefines.emplace_back( Util::StringFormat( "GRASS_LAYER_BEND_VECTORS {}", GRASS_BILLBOARD_LAYER_VECTORS ) );
            if ( grassSheen )
            {
                // Terrains whose grass has no sheen compile it out
                shaderDescriptor._globalDefines.emplace_back( Util::StringFormat( "GRASS_SHEEN_LAYERS {}", MAX_GRASS_BILLBOARD_LAYERS ) );
            }
            if ( flatLayers != 0u )
            {
                // Terrains without flat cards compile the flat path out
                shaderDescriptor._globalDefines.emplace_back( Util::StringFormat( "GRASS_FLAT_LAYERS {}u", flatLayers ) );
                shaderDescriptor._globalDefines.emplace_back( Util::StringFormat( "GRASS_FLAT_CARD_MIN_TANGENT_X {:.2f}f", g_grassFlatCardMinTangentX ) );
            }

            ShaderModuleDescriptor fragModule{ ShaderType::FRAGMENT, "grass.glsl" };
            if ( IsDepthPass( stagePass ) )
            {
                if ( stagePass._stage == RenderStage::SHADOW )
                {
                    fragModule._variant = "Shadow.VSM";

                    shaderDescriptor._modules.push_back( fragModule );
                    shaderDescriptor._name = "grassShadow";
                }
                else
                {
                    fragModule._variant = "PrePass";

                    shaderDescriptor._modules.push_back( fragModule );
                    shaderDescriptor._name = "grassPrePass";
                }
            }
            else
            {
                if ( stagePass._passType == RenderPassType::OIT_PASS )
                {
                    fragModule._variant = "Colour.OIT";
                    shaderDescriptor._name = "grassColourOIT";
                }
                else
                {
                    fragModule._variant = "Colour";
                    shaderDescriptor._name = "GrassColour";
                }
                shaderDescriptor._modules.push_back( fragModule );
            }

            return shaderDescriptor;
        } );

        WAIT_FOR_CONDITION( Get(_cullShaderGrass)->getState() == ResourceState::RES_LOADED &&
                            Get(_cullShaderTrees)->getState() == ResourceState::RES_LOADED );

        return SceneNode::load(context);
    }

    void Vegetation::saveSettingsToXML( const XML::Node& pt ) const
    {
        _cameraPush.saveToXML( pt );
        pt.ensureChild( "vegetation" ).ensureChild( "windAnimation" ).setValue( _windAnimation );
    }

    void Vegetation::loadSettingsFromXML( const XML::Node& pt )
    {
        _cameraPush.loadFromXML( pt );
        _windAnimation = pt.child( "vegetation" ).child( "windAnimation" ).value( _windAnimation );
    }

    void Vegetation::postLoad( SceneGraphNode* sgn )
    {
        SceneNode::postLoad( sgn );
        if ( _grassDrawData )
        {
            RenderingComponent* rComp = sgn->get<RenderingComponent>();
            rComp->setInstanceShaderBuffer( _grassDrawData.get(), grassChunkBase( sgn->dataFlag() ) );
            rComp->setInstanceCountSource( _grassVisibleCounts.get(), sgn->dataFlag() );
        }
    }

    U8 Vegetation::dirtyFlushMask() const noexcept
    {
        return to_base( DirtyFlushType::FINALIZE_NODE );
    }

    void Vegetation::flushSceneData( SceneGraphNode* sgn, SceneState& sceneState )
    {
        finalizeInstance( sgn, sceneState );
    }

    void Vegetation::finalizeInstance( SceneGraphNode* sgn, const SceneState& sceneState )
    {
        applyWindAnimation();
        VegetationInstance* instance = findInstance( sgn->dataFlag() );
        if ( instance == nullptr )
        {
            return;
        }

        if ( RigidBodyComponent* body = sgn->get<RigidBodyComponent>(); body != nullptr )
        {
            UpdateTrunkColliders( *body, instance->_trunkColliders, sceneState.waterBodies() );
        }
        if ( instance->_initialized )
        {
            return;
        }

        instance->_drawState._grassInstanceCount = to_U32( instance->_grassCandidates.size() );
        instance->_drawState._treeInstanceCount = to_U32( instance->_treeCandidates.size() );

        if ( !instance->_treeCandidates.empty() )
        {
            auto current = instance->_treeCandidates.begin();
            for ( size_t meshIndex = 0u; meshIndex < _treeMeshNames.size(); ++meshIndex )
            {
                VegetationTreeRange& range = instance->_treeRanges[meshIndex];
                range._offset = to_U32( current - instance->_treeCandidates.begin() );
                const F32 species = to_F32( meshIndex );
                const auto next = std::partition( current, instance->_treeCandidates.end(), [species]( const VegetationData& entry )
                {
                    return std::floor( entry._data.x ) == species;
                } );
                range._count = to_U32( next - current );
                current = next;
            }
            DIVIDE_ASSERT( current == instance->_treeCandidates.end(), "Tree candidate has an invalid species" );
        }

        prepareDraw( sgn, *instance );
        F32 instancePadding = 0.f;
        if ( instance->_drawState._grassInstanceCount > 0u )
        {
            const float4& scales = _descriptor.grassScales;
            F32 largestScale = std::max( { std::abs( scales.x ), std::abs( scales.y ), std::abs( scales.z ), std::abs( scales.w ) } );
            for ( const GrassClutterCard& card : _descriptor.grassClutter )
            {
                largestScale = std::max( largestScale, std::abs( card._scale ) );
            }
            const F32 maxScale = GrassPlacementMaxScale( _descriptor.grassPlacement ) * largestScale;
            instancePadding = _grassExtents.w * maxScale * VegetationGrassUprightFactor( _descriptor.grassPlacement._upright ) +
                              0.25f * std::max( 1.f, std::abs( maxScale - 1.f ) );
        }
        for ( const VegetationData& entry : instance->_grassCandidates )
        {
            instance->_grassBounds.add( entry );
        }
        for ( size_t meshIndex = 0u; meshIndex < instance->_treeRanges.size(); ++meshIndex )
        {
            VegetationTreeRange& range = instance->_treeRanges[meshIndex];
            if ( range._count == 0u )
            {
                continue;
            }
            DIVIDE_ASSERT( range._parentNode != nullptr && range._cullRadius > 0.f && range._height > 0.f );
            // Water hides a tree once it covers the foot. Undergrowth is sunk into the ground, so its foot can lie below water
            // that its top stands clear of.
            const F32 waterTestHeight = _descriptor.placementRules.layer( to_U32( meshIndex ) ) == TreeLayer::UNDERGROWTH ? range._height : 0.f;
            instancePadding = std::max( instancePadding, range._cullRadius * std::abs( _descriptor.treeScales[meshIndex] ) * Config::Vegetation::TREE_MAX_SIZE );
            // Rocks and fallen wood have no crown. They keep how far they are sunk into the ground instead.
            const bool isSolid     = _descriptor.placementRules.layer( to_U32( meshIndex ) ) == TreeLayer::UNDERGROWTH &&
                                     !_descriptor.treeSways[meshIndex];
            const F32 meshScale    = std::max( std::abs( _descriptor.treeScales[meshIndex] ), EPSILON_F32 );
            const F32 shaderHeight = isSolid ? -_descriptor.placementRules.sink( to_U32( meshIndex ) ) / meshScale : range._height;
            for ( size_t i = range._offset; i < to_size( range._offset ) + range._count; ++i )
            {
                instance->_treeCandidates[i]._data.y = range._cullRadius;
                instance->_treeCandidates[i]._data.z = waterTestHeight;
                instance->_treeCandidates[i]._data.w = shaderHeight;
                range._bounds.add( instance->_treeCandidates[i] );
            }
        }
        const F32 cameraPushFactor = _cameraPush._enabled
            ? VegetationGrassCameraPushFactor( _cameraPush._bendAngle )
            : 0.f;
        updateChunkBounds( sgn, *instance, sceneState.windDirX(), sceneState.windDirZ(), cameraPushFactor );

        if ( instancePadding > _instanceBoundsPadding )
        {
            _instanceBoundsPadding = instancePadding;
            const BoundingBox& terrainBounds = _descriptor.parentTerrain->getBounds();
            const float3 padding{ _instanceBoundsPadding };
            setBounds( BoundingBox{ terrainBounds._min - padding, terrainBounds._max + padding } );
            sgn->sceneGraph()->invalidateStaticGeometryBounds( *sgn );
        }

        if ( !instance->_grassCandidates.empty() )
        {
            DIVIDE_ASSERT( _grassData != nullptr );
            const BufferLock lock = _grassData->writeData(
                ElementRange<>{ grassChunkBase( sgn->dataFlag() ), instance->_drawState._grassInstanceCount },
                instance->_grassCandidates.data() );
            DIVIDE_UNUSED( lock );
            for ( VegetationData& entry : instance->_grassCandidates )
            {
                entry._data.z = -1.f;
            }
            const BufferLock drawLock = _grassDrawData->writeData(
                ElementRange<>{ grassChunkBase( sgn->dataFlag() ), instance->_drawState._grassInstanceCount },
                instance->_grassCandidates.data() );
            DIVIDE_UNUSED( drawLock );
        }
        if ( !instance->_treeCandidates.empty() )
        {
            DIVIDE_ASSERT( _treeData != nullptr );
            const BufferLock lock = _treeData->writeData(
                ElementRange<>{ treeChunkBase( sgn->dataFlag() ), instance->_drawState._treeInstanceCount },
                instance->_treeCandidates.data() );
            DIVIDE_UNUSED( lock );

            // Until the first cull compacts them, draw slots are explicitly culled.
            for ( VegetationData& entry : instance->_treeCandidates )
            {
                entry._data.z = -1.f;
            }
            DIVIDE_ASSERT( _treeDrawData != nullptr );
            const BufferLock drawLock = _treeDrawData->writeData(
                ElementRange<>{ treeChunkBase( sgn->dataFlag() ), instance->_drawState._treeInstanceCount },
                instance->_treeCandidates.data() );
            DIVIDE_UNUSED( drawLock );
        }
        vector<VegetationData>{}.swap( instance->_grassCandidates );
        vector<VegetationData>{}.swap( instance->_treeCandidates );
        instance->_initialized = true;
    }

    void Vegetation::applyWindAnimation()
    {
        // Runs on the main thread between the scene update and rendering, so no render task reads the defines.
        const bool windAnimation = _windAnimation;
        if ( windAnimation == _appliedWindAnimation.load( std::memory_order_relaxed ) )
        {
            return;
        }

        const auto applyDefine = [windDisabled = !windAnimation]( const Handle<Material> handle )
        {
            Material* material = Get( handle );
            if ( material == nullptr )
            {
                return;
            }

            material->setShaderDefine( ShaderType::COUNT, g_windDisabledDefine, windDisabled );
            material->lockInstancesForRead();
            for ( const Handle<Material> instance : material->getInstancesLocked() )
            {
                Material* instanceMaterial = Get( instance );
                if ( instanceMaterial != nullptr )
                {
                    instanceMaterial->setShaderDefine( ShaderType::COUNT, g_windDisabledDefine, windDisabled );
                }
            }
            material->unlockInstancesForRead();
        };

        LockGuard<Mutex> w_lock( _treeMaterialLock );
        applyDefine( _vegetationMaterial );
        for ( const auto& entry : _treeMaterials )
        {
            applyDefine( entry._variant );
        }
        _appliedWindAnimation.store( windAnimation, std::memory_order_relaxed );
    }

    U8 VegetationDecalLayerMask( const bool isTransparent, const std::optional<U8> authoredMask ) noexcept
    {
        if ( isTransparent )
        {
            // Wind-animated leaf cards would swim through world-space decal boxes
            return 0u;
        }
        return authoredMask.value_or( Config::Decals::VEGETATION_LAYER_MASK );
    }

    void Vegetation::loadMossMaps( std::atomic_uint& loadTasks )
    {
        const TreeMossSettings& moss = _descriptor.treeMoss;
        const bool growsMoss = std::ranges::any_of( _descriptor.treeSurfaces, []( const TreeSurfaceSettings& surface ) { return surface._moss > 0.f; } );
        if ( !growsMoss || moss._colourMap.empty() || moss._surfaceMap.empty() )
        {
            return;
        }

        ResourceDescriptor<Texture> maps( "Vegetation Moss" );
        maps.assetLocation( ResourcePath{ GetVariable( _descriptor.parentTerrain->descriptor(), "vegetationTextureLocation" ) } );
        maps.assetName( Util::StringFormat( "{},{}", moss._colourMap, moss._surfaceMap ) );
        maps.waitForReady( false );
        maps._propertyDescriptor._texType = TextureType::TEXTURE_2D_ARRAY;
        maps._propertyDescriptor._textureOptions._alphaChannelTransparency = false;
        _mossMaps = CreateResource( maps, loadTasks );
    }

    void Vegetation::groundTreeMaterial( Material& material, const TreeSurfaceSettings& surface ) const
    {
        if ( surface._groundHeight <= 0.f && surface._moss <= 0.f )
        {
            return;
        }

        const Terrain& terrain = *_descriptor.parentTerrain;
        const auto canLend = [&material]( const TextureSlot slot, const Handle<Texture> texture )
        {
            return texture != INVALID_HANDLE<Texture> && material.getTexture( slot ) == INVALID_HANDLE<Texture>;
        };
        const auto lendTexture = [&material, &canLend]( const TextureSlot slot, const Handle<Texture> texture, const SamplerDescriptor& sampler )
        {
            if ( !canLend( slot, texture ) )
            {
                return false;
            }
            Handle<Texture> reference = GetResourceRef( texture );
            if ( !material.setTexture( slot, reference, sampler, TextureOperation::NONE, true ) )
            {
                DestroyResource( reference );
                return false;
            }
            return true;
        };

        // These three slots are free on a metallic-roughness material without maps of its own in them
        const bool canGrowMoss = surface._moss > 0.f && canLend( TextureSlot::SPECULAR, _skyOpennessMap ) && canLend( TextureSlot::EMISSIVE, _mossMaps );
        const bool blends      = surface._groundHeight > 0.f && lendTexture( TextureSlot::UNIT1, terrain.groundColourMap(), TerrainFieldSampler() );
        if ( !blends && !canGrowMoss )
        {
            return;
        }
        const bool hasOpenness = lendTexture( TextureSlot::SPECULAR, _skyOpennessMap, TerrainFieldSampler() );
        const bool growsMoss   = canGrowMoss && hasOpenness && lendTexture( TextureSlot::EMISSIVE, _mossMaps, {} );

        material.addShaderDefine( "USE_ANCHORED_POSITION" );
        if ( hasOpenness )
        {
            material.addShaderDefine( ShaderType::FRAGMENT, "SKY_OPENNESS_MAP texSpecular" );
            terrain.addSkyOpennessDefines( material );
        }
        if ( blends )
        {
            const BoundingBox& bounds = terrain.getBounds();
            const float3 size = bounds._max - bounds._min;
            material.addShaderDefine( ShaderType::FRAGMENT, Util::StringFormat( "GROUND_BLEND_HEIGHT {:.6e}f", surface._groundHeight ) );
            material.addShaderDefine( ShaderType::FRAGMENT,
                                      Util::StringFormat( "TERRAIN_MAP_UV vec4({:.6f}, {:.6f}, {:.9f}, {:.9f})",
                                                          bounds._min.x,
                                                          bounds._min.z,
                                                          1.f / size.x,
                                                          1.f / size.z ) );
            const float4 variation = terrain.descriptor()._groundVariation.shaderValue();
            material.addShaderDefine( ShaderType::FRAGMENT,
                                      Util::StringFormat( "GROUND_VARIATION vec4({:.6f}, {:.6f}, {:.6f}, {:.6f})",
                                                          variation.x,
                                                          variation.y,
                                                          variation.z,
                                                          variation.w ) );
        }
        if ( growsMoss )
        {
            material.addShaderDefine( ShaderType::FRAGMENT, Util::StringFormat( "SURFACE_GROWTH {:.4f}f", surface._moss ) );
            material.addShaderDefine( ShaderType::FRAGMENT, Util::StringFormat( "SURFACE_GROWTH_TILE {:.4f}f", _descriptor.treeMoss._tileSize ) );
        }
    }

    Handle<Material> Vegetation::treeMaterialFor( const Handle<Material> source, const TreeSurfaceSettings& meshSurface )
    {
        // Leaves take no part, so meshes that share them keep sharing one variant
        const TreeSurfaceSettings surface = Get( source )->hasTransparency() ? TreeSurfaceSettings{} : meshSurface;

        LockGuard<Mutex> w_lock( _treeMaterialLock );
        for ( const TreeMaterial& material : _treeMaterials )
        {
            if ( material._source == source && material._surface == surface )
            {
                return material._variant;
            }
        }

        Handle<Material> variant = INVALID_HANDLE<Material>;
        // Meshes may use different materials of the same name. A clone finds an existing resource by its name, so each needs its own.
        const string suffix = Util::StringFormat( "_vegetation_{}_{}_{}_{}_{}", //format
                                                  getGUID(),                    //owner
                                                  _maxTreeInstances,            //maxInstances
                                                  Get( source )->getGUID(),     //source
                                                  surface._groundHeight,        //groundHeight
                                                  surface._moss );              //moss
        if ( !Material::Clone( source, variant, suffix.c_str() ) || variant == INVALID_HANDLE<Material> )
        {
            Console::errorfn( LOCALE_STR( "ERROR_VEGETATION_FAILED_CREATE_VEGETATION_TREE_MATERIAL" ), Get( source )->resourceName().c_str() );
            return INVALID_HANDLE<Material>;
        }

        ResourcePtr<Material> material = Get( variant );
        Material::ShaderData shaderData = material->baseShaderData();
        shaderData._depthShaderVertSource = "tree";
        shaderData._depthShaderVertVariant = "";
        shaderData._shadowShaderVertVariant = "";
        shaderData._colourShaderVertSource = "tree";
        shaderData._colourShaderVertVariant = "";
        material->baseShaderData( shaderData );
        material->addShaderDefine( ShaderType::VERTEX, "SHARE_NORMAL_MAP_SLOT" );
        material->addShaderDefine( Util::StringFormat( "MAX_TREE_INSTANCES {}", _maxTreeInstances ) );
        {
            const TreeWindSettings& wind = _descriptor.treeWind;
            material->addShaderDefine( ShaderType::VERTEX,
                                       Util::StringFormat( "TREE_WIND_TRUNK vec4({:.6f}, {:.6f}, {:.6f}, {:.6f})",
                                                           wind._lean, wind._calm, wind._sway, wind._swayFrequency ) );
            material->addShaderDefine( ShaderType::VERTEX,
                                       Util::StringFormat( "TREE_WIND_CANOPY vec4({:.6f}, {:.6f}, {:.6f}, {:.6f})",
                                                           wind._branch, wind._branchFrequency, wind._flutter, wind._flutterFrequency ) );
            material->addShaderDefine( ShaderType::VERTEX, Util::StringFormat( "TREE_WIND_VARIETY {:.6f}", wind._variety ) );
        }
        // tree.glsl works out how much of the sky each vertex sees through the canopy (vegetationCanopy.cmn). That stands
        // in for the top-down sky test, which resolves roofs and has no trees in its map.
        material->addShaderDefine( "USE_VERTEX_OCCLUSION" );
        material->addShaderDefine( "USE_VERTEX_TINT" );
        material->addShaderDefine( ShaderType::FRAGMENT, "DISABLE_WORLD_AO" );
        if ( material->hasTransparency() )
        {
            // Cutout surfaces are the leaves. tree.glsl turns their normals to face out of the canopy, for both faces.
            material->addShaderDefine( ShaderType::VERTEX, "TREE_CANOPY_LEAVES" );
            material->addShaderDefine( ShaderType::FRAGMENT, "USE_SHARED_FACE_NORMAL" );
            // Leaves pass sunlight through. tree.glsl gives each vertex its share (vegetationCanopy.cmn).
            material->addShaderDefine( "USE_VERTEX_TRANSMISSION" );
        }
        else
        {
            groundTreeMaterial( *material, surface );
        }
        if ( !_appliedWindAnimation.load( std::memory_order_relaxed ) )
        {
            material->addShaderDefine( g_windDisabledDefine );
        }
        material->properties().isInstanced( true );
        material->properties().isStatic( false );
        // Leaf cards are cutouts: they must occlude each other through the depth buffer, which blended OIT cannot do.
        material->properties().alphaTested( true );
        const U32 updateResult = material->update( 0u ); // settles hasTransparency()
        DIVIDE_UNUSED( updateResult );
        auto& properties = material->properties();
        const auto authoredLayers = properties.decalLayerMaskAuthored() ? std::optional<U8>{ properties.decalLayerMask() } : std::nullopt;
        const U8 decalLayers = VegetationDecalLayerMask( material->hasTransparency(), authoredLayers );
        properties.decalLayerMask( decalLayers );
        const bool decalsChanged = material->setShaderDefine( ShaderType::COUNT, "NO_DECALS", decalLayers == 0u );
        DIVIDE_UNUSED( decalsChanged );
        _treeMaterials.emplace_back( source, variant, surface );
        return MOV(variant);
    }

    void Vegetation::prepareDraw( SceneGraphNode* sgn, VegetationInstance& instance )
    {
        RenderingComponent* owner = sgn->get<RenderingComponent>();
        if ( instance._drawState.hasInstances() )
        {
            owner->primitiveRestartRequired( true );
            owner->instantiateMaterial( _vegetationMaterial );
            owner->occlusionCull( false ); ///< We handle our own culling
            owner->dataFlag( to_F32( sgn->dataFlag() ) );
            owner->setPreparationOwner( owner );
            // Package LoD picks the billboard-plane partition (6 → 3 → 2). The cull shader's per-instance
            // fade thins coverage at the visibility edge so chunks do not hard-cut.
        }

        const U32 ID = sgn->dataFlag();

        for ( size_t meshID = 0u; meshID < _treeMeshNames.size(); ++meshID )
        {
            VegetationTreeRange& range = instance._treeRanges[meshID];
            if ( range._count == 0u )
            {
                continue;
            }
            Handle<Mesh> crtMesh = INVALID_HANDLE<Mesh>;
            const auto& meshName = _treeMeshNames[meshID];
            for ( const Handle<Mesh> mesh : _treeMeshes )
            {
                if ( Get( mesh )->assetName() == meshName )
                {
                    crtMesh = mesh;
                    break;
                }
            }
            if ( crtMesh == INVALID_HANDLE<Mesh> )
            {
                Console::errorfn( LOCALE_STR( "ERROR_VEGETATION_TREE_MESH_LOAD" ), meshName.c_str() );
                continue;
            }

            constexpr U32 normalMask = to_base( ComponentType::TRANSFORM ) |
                                       to_base( ComponentType::BOUNDS ) |
                                       to_base( ComponentType::NETWORKING ) |
                                       to_base( ComponentType::RENDERING );

            SceneGraphNodeDescriptor nodeDescriptor = {};
            nodeDescriptor._componentMask = normalMask;
            nodeDescriptor._usageContext = NodeUsageContext::NODE_STATIC;
            nodeDescriptor._serialize = false;
            nodeDescriptor._persistOnReset = true;
            nodeDescriptor._instanceCount = range._count;
            nodeDescriptor._nodeHandle = FromSharedHandle( crtMesh );
            Util::StringFormatTo( nodeDescriptor._name, "Trees_chunk_{}_species_{}", ID, meshID );
            range._parentNode = sgn->addChildNode( nodeDescriptor );

            TransformComponent* tComp = range._parentNode->get<TransformComponent>();
            const float4& offset = instance._chunk->getOffsetAndSize();
            tComp->setPositionX( offset.x + offset.z * 0.5f );
            tComp->setPositionZ( offset.y + offset.w * 0.5f );
            tComp->setScale( _descriptor.treeScales[meshID] );

            DIVIDE_ASSERT( _treeDrawData != nullptr && _treeVisibleCounts != nullptr );
            quatf modelRotation;
            modelRotation.fromEuler( Angle::to_RADIANS( vec3<Angle::DEGREES_F>( _descriptor.treeRotations[meshID] ) ) );
            F32 cullRadius = 0.f;
            F32 height = 0.f;
            const U32 treeBase = treeChunkBase( ID ) + range._offset;
            ForEachTreeRenderingComponent( *range._parentNode, [this, ID, treeBase, countElement = to_U32( to_size( ID ) * MAX_VEGETATION_TREE_MESHES + meshID ), meshID, owner, &modelRotation, &cullRadius, &height]( RenderingComponent& rComp )
            {
                rComp.parentSGN()->setFlag( SceneGraphNode::Flags::VEGETATION_TREE );
                rComp.lodCounterGroup( TreeLoDCounterGroup() );
                if ( BoundsComponent* bounds = rComp.parentSGN()->get<BoundsComponent>() )
                {
                    // The node bounds cover every tree of the chunk's species, which is no collision shape.
                    bounds->collisionsEnabled( false );
                }
                rComp.dataFlag( to_F32( ID ) );
                rComp.setInstanceShaderBuffer( _treeDrawData.get(), treeBase );
                rComp.setInstanceCountSource( _treeVisibleCounts.get(), countElement );
                rComp.setPreparationOwner( owner );
                rComp.occlusionCull( false );
                const SceneNode& node = rComp.parentSGN()->getNode();
                if ( node.type() == SceneNodeType::TYPE_SUBMESH )
                {
                    const Handle<Material> source = node.getMaterialTemplate();
                    if ( source == INVALID_HANDLE<Material> )
                    {
                        Console::errorfn( LOCALE_STR( "ERROR_VEGETATION_TREE_SUBMESH_HAS_NO_MATERIAL" ), node.resourceName().c_str() );
                        return;
                    }
                    const Handle<Material> variant = treeMaterialFor( source, _descriptor.treeSurfaces[meshID] );
                    if ( variant != INVALID_HANDLE<Material> )
                    {
                        rComp.instantiateMaterial( variant );
                    }
                    cullRadius = std::max( cullRadius, VegetationTreeCullRadius( node.getBounds() ) );
                    height = std::max( height, VegetationTreeHeight( node.getBounds(), modelRotation ) );
                }
            } );
            DIVIDE_ASSERT( cullRadius > 0.f, "Tree mesh has no valid culling bounds" );
            const F32 shaderHeight = VegetationTreeShaderHeight( height, cullRadius );
            if ( shaderHeight > height )
            {
                // Every chunk that plants the species gets here: report the mesh once.
                static_assert( MAX_VEGETATION_TREE_MESHES <= 32u, "One reported bit per tree species" );
                const U32 meshBit = 1u << meshID;
                if ( (_flatTreeMeshesReported.fetch_or( meshBit, std::memory_order_relaxed ) & meshBit) == 0u )
                {
                    Console::errorfn( LOCALE_STR( "ERROR_VEGETATION_TREE_MESH_HAS_NO_HEIGHT_ABOVE" ),
                                      meshName.c_str() );
                }
            }
            range._cullRadius = cullRadius;
            range._height = shaderHeight;
        }
    }

    void Vegetation::updateChunkBounds( SceneGraphNode* sgn, VegetationInstance& instance, const F32 windX, const F32 windZ, const F32 cameraPushFactor ) const
    {
        // The padding only grows, so wind that keeps changing direction does not rebuild the bounds every frame.
        const float2 wind{ std::max( instance._boundsWind.x, std::abs( windX ) ),
                           std::max( instance._boundsWind.y, std::abs( windZ ) ) };
        const F32 pushFactor = std::max( instance._boundsCameraPushFactor, cameraPushFactor );
        if ( wind == instance._boundsWind && COMPARE( pushFactor, instance._boundsCameraPushFactor ) )
        {
            return;
        }
        instance._boundsWind = wind;
        instance._boundsCameraPushFactor = pushFactor;

        // A chunk without instances keeps its terrain chunk's box.
        BoundingBox chunkBounds = instance._chunk->bounds();
        bool hasInstanceBounds = false;
        const auto addInstanceBounds = [&chunkBounds, &hasInstanceBounds]( const BoundingBox& bounds )
        {
            if ( hasInstanceBounds )
            {
                chunkBounds.add( bounds );
            }
            else
            {
                chunkBounds = bounds;
                hasInstanceBounds = true;
            }
        };

        if ( !instance._grassBounds.empty() )
        {
            const F32 reach = VegetationGrassReach( _grassExtents,                             // grassExtents
                                                    instance._grassBounds._maxScale,           // scale
                                                    wind.x,                                    // windX
                                                    wind.y,                                    // windZ
                                                    GrassWindMaxTurn( _descriptor.grassWind ), // windMaxTurn
                                                    instance._boundsCameraPushFactor );        // cameraPushFactor
            addInstanceBounds( instance._grassBounds.padded( reach * VegetationGrassUprightFactor( _descriptor.grassPlacement._upright ) ) );
        }

        for ( const VegetationTreeRange& range : instance._treeRanges )
        {
            if ( range._parentNode == nullptr || range._bounds.empty() )
            {
                continue;
            }

            const BoundingBox treeBounds = range._bounds.padded( VegetationTreeReach( range._cullRadius,
                                                                                     range._bounds._maxScale,
                                                                                     wind.x,
                                                                                     wind.y,
                                                                                     TreeWindPadding( _descriptor.treeWind ) ) );
            ForEachTreeNode( *range._parentNode, [&treeBounds]( SceneGraphNode& node )
            {
                if ( BoundsComponent* bounds = node.get<BoundsComponent>() )
                {
                    bounds->setWorldBoundsOverride( treeBounds );
                }
            } );
            addInstanceBounds( treeBounds );
        }

        sgn->get<BoundsComponent>()->setWorldBoundsOverride( chunkBounds );
    }

    void Vegetation::prepareRender( SceneGraphNode* sgn,
                                    RenderingComponent& rComp,
                                    RenderPackage& pkg,
                                    GFX::MemoryBarrierCommand& postDrawMemCmd,
                                    RenderStagePass renderStagePass,
                                    const CameraSnapshot& cameraSnapshot,
                                    bool refreshData )
    {
        Handle<GFX::CommandBuffer> preparationHandle = INVALID_HANDLE<GFX::CommandBuffer>;
        if ( refreshData )
        {
            pkg.independentCompute( false );
            preparationHandle = GetPreparationCommandBuffer( pkg );
            DIVIDE_ASSERT( preparationHandle != INVALID_HANDLE<GFX::CommandBuffer> );
            GFX::Get( preparationHandle )->clear();
            GFX::Get( GetOcclusionCommandBuffer( pkg ) )->clear();
        }

        VegetationInstance* instance = findInstance( sgn->dataFlag() );
        if ( !DIVIDE_ASSERT( instance != nullptr, "Vegetation chunk has no registered instance" ) )
        {
            GFX::Get( GetCommandBuffer( pkg ) )->clear();
            return;
        }

        if ( instance->_drawState._grassInstanceCount > 0u )
        {
            UniformData* uniforms = pkg.pushConstantsCmd()._uniformData;
            const CameraTrail& trail = instance->context().gfx().activeCameraTrail();
            const float4 trailBounds = VegetationGrassCameraPushBounds( trail, _cameraPush._radius );
            const float3 nearestRoot = instance->_grassBounds._origins.nearestPoint( trailBounds.xyz );
            const F32 trailReach = trailBounds.w;

            // A chunk the trail cannot reach gets a zero bend angle, so its vertices skip the trail and its cull adds no padding.
            F32 bendAngle = 0.f;
            std::array<float4, CameraTrail::SAMPLE_COUNT> trailSamples{};
            if ( _cameraPush._enabled &&
                 SQUARED( nearestRoot.x - trailBounds.x ) + SQUARED( nearestRoot.z - trailBounds.z ) <= SQUARED( trailReach ) )
            {
                std::array<F32, CameraTrail::SAMPLE_COUNT> weights;
                VegetationGrassCameraPushWeights( trail, _cameraPush._springFrequency, _cameraPush._springDamping, weights );
                for ( U8 i = 0u; i < CameraTrail::SAMPLE_COUNT; ++i )
                {
                    trailSamples[i].set( trail._eyes[i], weights[i] );
                }
                bendAngle = Angle::to_RADIANS( Angle::DEGREES_F{ _cameraPush._bendAngle } ).value;
            }

            const F32 releaseStep = g_grassCameraPushReleaseSpeed * Time::MicrosecondsToSeconds<F32, U64>( CameraTrail::SAMPLE_INTERVAL_US );
            uniforms->set( _ID( "dvd_grassCameraPush" ), PushConstantType::VEC4,
                           float4{ _cameraPush._radius, bendAngle, 1.f / releaseStep, _cameraPush._height } );
            uniforms->set( _ID( "dvd_grassCameraTrailBounds" ), PushConstantType::VEC4, trailBounds );
            uniforms->set( _ID( "dvd_grassCameraTrail" ), PushConstantType::VEC4, trailSamples );

            const GrassGroundBlendSettings& groundBlend = _descriptor.grassGroundBlend;
            const BoundingBox& terrainBounds = _descriptor.parentTerrain->getBounds();
            const float3 terrainSize = terrainBounds._max - terrainBounds._min;
            // The roots let go of the ground's colour over the band in which the terrain takes the grass's
            const bool tintsTerrain = groundBlend._tintStrength > 0.f;
            const F32 rootFadeStart = tintsTerrain ? groundBlend._tintStart * _grassDistance : F32_MAX * 0.25f;
            const F32 rootFadeEnd = tintsTerrain ? std::max( groundBlend._tintEnd * _grassDistance, rootFadeStart + 1.f ) : F32_MAX * 0.5f;
            uniforms->set( _ID( "dvd_grassGroundUV" ), PushConstantType::VEC4,
                           float4{ terrainBounds._min.x, terrainBounds._min.z, 1.f / terrainSize.x, 1.f / terrainSize.z } );
            uniforms->set( _ID( "dvd_grassRootBlend" ), PushConstantType::VEC4,
                           float4{ groundBlend._rootHeight, groundBlend._rootStrength, groundBlend._rootOcclusion, groundBlend._footLift } );
            uniforms->set( _ID( "dvd_grassRootFade" ), PushConstantType::VEC2, float2{ rootFadeStart, rootFadeEnd } );
            uniforms->set( _ID( "dvd_grassSlope" ), PushConstantType::VEC2, float2{ _descriptor.grassPlacement._upright, _descriptor.grassPlacement._tuft } );
            uniforms->set( _ID( "dvd_groundVariation" ), PushConstantType::VEC4, _descriptor.parentTerrain->descriptor()._groundVariation.shaderValue() );
            uniforms->set( _ID( "dvd_grassLayerBend" ), PushConstantType::VEC4, _grassLayerBend );
            uniforms->set( _ID( "dvd_grassLayerHeight" ), PushConstantType::VEC4, _grassLayerHeight );
            if ( _grassSheenEnabled )
            {
                // Grass without sheen compiles the uniform out
                uniforms->set( _ID( "dvd_grassLayerSheen" ), PushConstantType::VEC4, _grassLayerSheen );
            }
            uniforms->set( _ID( "dvd_grassWind" ), PushConstantType::VEC4,
                           PackGrassWind( _descriptor.grassWind, g_grassBladeFadeStart * _grassDistance, g_grassBladeFadeEnd * _grassDistance ) );
        }

        if ( IsZPrePass( renderStagePass ) )
        {
            STUBBED("Vegetation::prepareRender: Vegetation motion vectors are intentionally zeroed until previous instance and deformation state is implemented.");
        }

        {
            LockGuard<Mutex> w_lock( _geometryLock );
            _buffer->commitData( postDrawMemCmd );
            rComp.setIndexBufferElementOffset( _buffer->firstIndexOffsetCount() );
        }

        Handle<GFX::CommandBuffer> cmdBuffer = GetCommandBuffer( pkg );
        DIVIDE_ASSERT(cmdBuffer != INVALID_HANDLE<GFX::CommandBuffer>);

        GFX::CommandBuffer& bufferInOut = *GFX::Get(cmdBuffer);
        bufferInOut.clear();

        const auto bindVegetationData = [&]( GFX::CommandBuffer& buffer )
        {
            auto cmd = GFX::EnqueueCommand<GFX::BindShaderResourcesCommand>( buffer );
            if ( _treeData )
            {
                DescriptorSetBinding& binding = AddBinding( *cmd, PerPassSlot::TREE_DATA, ShaderStageVisibility::ALL );
                Set( binding._data, _treeData.get(), { 0u, _treeData->getPrimitiveCount() } );
            }
            if ( _grassData )
            {
                DescriptorSetBinding& binding = AddBinding( *cmd, PerPassSlot::GRASS_DATA, ShaderStageVisibility::ALL );
                Set( binding._data, _grassData.get(), { 0u, _grassData->getPrimitiveCount() } );
            }
            if ( _treeDrawData )
            {
                DescriptorSetBinding& binding = AddBinding( *cmd, PerPassSlot::COMPACTED_INSTANCE_DATA, ShaderStageVisibility::COMPUTE );
                Set( binding._data, _treeDrawData.get(), { 0u, _treeDrawData->getPrimitiveCount() } );
            }
            if ( _treeVisibleCounts )
            {
                DescriptorSetBinding& binding = AddBinding( *cmd, PerPassSlot::VISIBLE_INSTANCE_COUNTS, ShaderStageVisibility::COMPUTE );
                Set( binding._data, _treeVisibleCounts.get(), { 0u, _treeVisibleCounts->getPrimitiveCount() } );
            }
        };

        if ( _grassData || _treeData )
        {
            bindVegetationData( bufferInOut );
        }

        if ( refreshData )
        {
            GFX::CommandBuffer& preparation = *GFX::Get( preparationHandle );
            if ( instance->_drawState.hasInstances() )
            {
                GFX::SendPushConstantsCommand cullConstantsCmd = pkg.additionalPushConstantsCmd();
                UniformData* uniforms = cullConstantsCmd._uniformData;
                const float3& rangeCameraEye = VegetationRangeEye( renderStagePass._stage,
                                                                   cameraSnapshot._eye,
                                                                   sgn->sceneGraph()->parentScene().displayCamera()->snapshot()._eye );
                const auto& renderingConfig = instance->context().config().rendering;
                const F32 effectiveGrassDistance = VegetationEffectiveGrassDistance(
                    renderStagePass,
                    _grassDistance,
                    renderingConfig.reflection.grassVisibilityDistance );
                const F32 effectiveTreeDistance = VegetationEffectiveTreeDistance(
                    renderStagePass,
                    _treeDistance,
                    renderingConfig.shadowMapping.csm.treeShadowDistance,
                    renderingConfig.shadowMapping.csm.treeShadowMaxCascade,
                    renderingConfig.reflection.treeVisibilityDistance );

                uniforms->set( _ID( "dvd_cameraPosition" ), PushConstantType::VEC3, rangeCameraEye );
                uniforms->set( _ID( "dvd_frustumPlanes" ), PushConstantType::VEC4, cameraSnapshot._frustumPlanes );
                uniforms->set( _ID( "dvd_grassVisibilityDistance" ), PushConstantType::FLOAT, effectiveGrassDistance );
                uniforms->set( _ID( "dvd_treeVisibilityDistance" ), PushConstantType::FLOAT, effectiveTreeDistance );
                uniforms->set( _ID( "dvd_grassExtents" ), PushConstantType::VEC4, _grassExtents );
                uniforms->set( _ID( "dvd_grassWindMaxTurn" ), PushConstantType::FLOAT, GrassWindMaxTurn( _descriptor.grassWind ) );
                uniforms->set( _ID( "dvd_grassSlope" ), PushConstantType::VEC2, float2{ _descriptor.grassPlacement._upright, _descriptor.grassPlacement._tuft } );
                uniforms->set( _ID( "dvd_treeWindPadding" ), PushConstantType::FLOAT, TreeWindPadding( _descriptor.treeWind ) );
                uniforms->set( _ID( "dvd_terrainChunkOffset" ), PushConstantType::UINT, sgn->dataFlag() );
                uniforms->set( _ID( "dvd_grassChunkBase" ), PushConstantType::UINT,
                               instance->_drawState._grassInstanceCount > 0u ? grassChunkBase( sgn->dataFlag() ) : 0u );
                uniforms->set( _ID( "dvd_treeChunkBase" ), PushConstantType::UINT,
                               instance->_drawState._treeInstanceCount > 0u ? treeChunkBase( sgn->dataFlag() ) : 0u );
                uniforms->set( _ID( "dvd_grassInstanceCount" ), PushConstantType::UINT, instance->_drawState._grassInstanceCount );
                uniforms->set( _ID( "dvd_treeInstanceCount" ), PushConstantType::UINT, instance->_drawState._treeInstanceCount );
                {
                    const bool treesSway = _appliedWindAnimation.load( std::memory_order_relaxed ) &&
                                           TreeWindAnimatedInPass( renderStagePass, renderingConfig.shadowMapping.csm.treeWindMaxCascade );
                    std::array<uint4, TREE_RANGE_VECTORS> treeRangeOffsets{};
                    std::array<uint4, TREE_RANGE_VECTORS> treeRangeCounts{};
                    std::array<float4, TREE_RANGE_VECTORS> treeMeshDistances{};
                    std::array<uint4, TREE_RANGE_VECTORS> treeWindAnimated{};
                    for ( size_t mesh = 0u; mesh < MAX_VEGETATION_TREE_MESHES; ++mesh )
                    {
                        treeRangeOffsets[mesh / 4u][mesh % 4u]  = instance->_treeRanges[mesh]._offset;
                        treeRangeCounts[mesh / 4u][mesh % 4u]   = instance->_treeRanges[mesh]._count;
                        treeMeshDistances[mesh / 4u][mesh % 4u] = VegetationTreeMeshDistance( renderStagePass, effectiveTreeDistance, _descriptor.treeDrawDistances[mesh] );
                        treeWindAnimated[mesh / 4u][mesh % 4u]  = treesSway && _descriptor.treeSways[mesh] ? 1u : 0u;
                    }
                    uniforms->set( _ID( "dvd_treeMeshDistances" ), PushConstantType::VEC4, treeMeshDistances );
                    uniforms->set( _ID( "dvd_treeWindAnimated" ), PushConstantType::UVEC4, treeWindAnimated );
                    uniforms->set( _ID( "dvd_treeRangeOffsets" ), PushConstantType::UVEC4, treeRangeOffsets );
                    uniforms->set( _ID( "dvd_treeRangeCounts" ), PushConstantType::UVEC4, treeRangeCounts );
                }
                // Uncropped as in GFXDevice::occlusionCull: the Hi-Z buffer spans the whole target
                uniforms->set( _ID( "dvd_occlusionViewProjection" ), PushConstantType::MAT4, Camera::FullViewProjection( cameraSnapshot ) );
                // The dispatch runs after every local player's pass is recorded, and each pass prepares this package again
                CullConstantSnapshots().record( GFXDevice::FrameCount(), *uniforms, [&cullConstantsCmd]( UniformData& snapshot )
                {
                    cullConstantsCmd._uniformData = &snapshot;
                } );

                // Cull in every pass that can still draw the instances, even at zero distance: the dispatch then writes
                // an empty visible count that replaces the previous results. Grass never draws into shadow maps and
                // far-cascade tree nodes are rejected on the CPU, so those passes skip the dispatch.
                const bool cullGrass = renderStagePass._stage != RenderStage::SHADOW &&
                                       instance->_drawState._grassInstanceCount > 0u;
                const bool cullTrees = TreeShadowEnabledForPass( renderStagePass, renderingConfig.shadowMapping.csm.treeShadowMaxCascade ) &&
                                       instance->_drawState._treeInstanceCount > 0u;
                const auto addInstanceLocks = [&]( GFX::MemoryBarrierCommand& command, const BufferSyncUsage usage )
                {
                    if ( cullGrass )
                    {
                        DIVIDE_ASSERT( _grassData != nullptr );
                        command._bufferLocks.emplace_back( BufferLock
                        {
                            ._range = VegetationBufferRange( grassChunkBase( sgn->dataFlag() ), instance->_drawState._grassInstanceCount ),
                            ._type = usage,
                            ._buffer = _grassDrawData->getBufferImpl()
                        } );
                        command._bufferLocks.emplace_back( BufferLock
                        {
                            ._range = { to_size( sgn->dataFlag() ) * sizeof( U32 ), sizeof( U32 ) },
                            ._type = usage,
                            ._buffer = _grassVisibleCounts->getBufferImpl()
                        } );
                    }
                    if ( cullTrees )
                    {
                        DIVIDE_ASSERT( _treeData != nullptr );
                        command._bufferLocks.emplace_back( BufferLock
                        {
                            ._range = VegetationBufferRange( treeChunkBase( sgn->dataFlag() ), instance->_drawState._treeInstanceCount ),
                            ._type = usage,
                            ._buffer = _treeData->getBufferImpl()
                        } );
                        DIVIDE_ASSERT( _treeDrawData != nullptr && _treeVisibleCounts != nullptr );
                        command._bufferLocks.emplace_back( BufferLock
                        {
                            ._range = VegetationBufferRange( treeChunkBase( sgn->dataFlag() ), instance->_drawState._treeInstanceCount ),
                            ._type = usage,
                            ._buffer = _treeDrawData->getBufferImpl()
                        } );
                        command._bufferLocks.emplace_back( BufferLock
                        {
                            ._range = { to_size( sgn->dataFlag() ) * MAX_VEGETATION_TREE_MESHES * sizeof( U32 ), MAX_VEGETATION_TREE_MESHES * sizeof( U32 ) },
                            ._type = usage,
                            ._buffer = _treeVisibleCounts->getBufferImpl()
                        } );
                    }
                };

                const auto recordCull = [&]( GFX::CommandBuffer& commands, const bool occlusion )
                {
                    auto beforeCull = GFX::EnqueueCommand<GFX::MemoryBarrierCommand>( commands );
                    addInstanceLocks( *beforeCull, BufferSyncUsage::GPU_READ_TO_GPU_WRITE );
                    addInstanceLocks( *beforeCull, BufferSyncUsage::GPU_WRITE_TO_GPU_WRITE );
                    GFX::EnqueueCommand<GFX::BeginDebugScopeCommand>( commands )->_scopeName = occlusion ? "Occlude Vegetation" : "Cull Vegetation";
                    bindVegetationData( commands );
                    GFX::DispatchShaderTaskCommand computeCmd = {};
                    if ( cullGrass )
                    {
                        auto resources = GFX::EnqueueCommand<GFX::BindShaderResourcesCommand>( commands );
                        Set( AddBinding( *resources, PerPassSlot::COMPACTED_INSTANCE_DATA, ShaderStageVisibility::COMPUTE )._data,
                             _grassDrawData.get(), { 0u, _grassDrawData->getPrimitiveCount() } );
                        Set( AddBinding( *resources, PerPassSlot::VISIBLE_INSTANCE_COUNTS, ShaderStageVisibility::COMPUTE )._data,
                             _grassVisibleCounts.get(), { 0u, _grassVisibleCounts->getPrimitiveCount() } );
                        computeCmd._workGroupSize.set( 1, 1, 1 );
                        GFX::EnqueueCommand<GFX::BindPipelineCommand>( commands )->_pipeline = occlusion ? _occlusionPipelineGrass : _cullPipelineGrass;
                        GFX::EnqueueCommand( commands, cullConstantsCmd );
                        GFX::EnqueueCommand( commands, computeCmd );
                    }
                    if ( cullTrees )
                    {
                        bindVegetationData( commands );
                        // One workgroup per species: each compacts its own range into the draw buffer.
                        computeCmd._workGroupSize.set( to_U32( _treeMeshNames.size() ), 1, 1 );
                        GFX::EnqueueCommand<GFX::BindPipelineCommand>( commands )->_pipeline = occlusion ? _occlusionPipelineTrees : _cullPipelineTrees;
                        GFX::EnqueueCommand( commands, cullConstantsCmd );
                        GFX::EnqueueCommand( commands, computeCmd );
                    }

                    GFX::EnqueueCommand<GFX::EndDebugScopeCommand>( commands );
                    auto afterCull = GFX::EnqueueCommand<GFX::MemoryBarrierCommand>( commands );
                    addInstanceLocks( *afterCull, BufferSyncUsage::GPU_WRITE_TO_GPU_READ );
                };
                if ( cullGrass || cullTrees )
                {
                    recordCull( preparation, false );
                    if ( renderStagePass._stage != RenderStage::SHADOW )
                    {
                        recordCull( *GFX::Get( GetOcclusionCommandBuffer( pkg ) ), true );
                    }
                    pkg.independentCompute( true );
                }
            }
        }

        SceneNode::prepareRender( sgn, rComp, pkg, postDrawMemCmd, renderStagePass, cameraSnapshot, refreshData );
    }

    void Vegetation::sceneUpdate( const U64 deltaTimeUS,
                                  SceneGraphNode* sgn,
                                  SceneState& sceneState )
    {
        PROFILE_SCOPE_AUTO( Profiler::Category::Scene );

        VegetationInstance* instance = findInstance( sgn->dataFlag() );
        if ( instance != nullptr && instance->_drawState.hasInstances() )
        {
            DIVIDE_ASSERT( getState() == ResourceState::RES_LOADED );
            const F32 windX = sceneState.windDirX();
            const F32 windZ = sceneState.windDirZ();
            const F32 cameraPushFactor = _cameraPush._enabled
                ? VegetationGrassCameraPushFactor( _cameraPush._bendAngle )
                : 0.f;
            // Each chunk writes only its own nodes' bounds.
            updateChunkBounds( sgn, *instance, windX, windZ, cameraPushFactor );

            LockGuard<Mutex> w_lock( _sceneUpdateLock );
            const F32 windPadding = _instanceBoundsPadding * (1.f + cameraPushFactor) *
                (1.f + VegetationGrassSwayFactor( windX, windZ, GrassWindMaxTurn( _descriptor.grassWind ) )) + 0.75f;
            if (windPadding > _windBoundsPadding)
            {
                _windBoundsPadding = windPadding;
                const BoundingBox& terrainBounds = _descriptor.parentTerrain->getBounds();
                const float3 padding{windPadding};
                setBounds(BoundingBox{terrainBounds._min - padding, terrainBounds._max + padding});
                sgn->sceneGraph()->invalidateStaticGeometryBounds(*sgn);
            }
            // Runs while wind animation is off too, so switching it off redraws the swaying cascades in the rest pose.
            if (instance->_drawState._treeInstanceCount > 0u &&
                _windShadowState.update(GFXDevice::FrameCount(), deltaTimeUS, float3{windX, windZ, ValidWindSpeed( sceneState.windSpeed() )},
                                        _appliedWindAnimation.load(std::memory_order_relaxed)))
            {
                BoundingSphere bounds;
                bounds.fromBoundingBox(getBounds());
                LightPool& lights = *sceneState.parentScene().lightPool();
                const auto& csm = instance->context().config().rendering.shadowMapping.csm;
                lights.invalidateShadowLayers(bounds, TreeWindCascadeMask(csm.treeWindMaxCascade, csm.treeShadowMaxCascade), LightType::DIRECTIONAL);
                const F32 nearTreeRange = 0.33f *
                    std::min(sceneState.renderState().treeVisibility(), sceneState.renderState().generalVisibility());
                if (nearTreeRange > 0.f)
                {
                    const BoundingSphere nearBounds{sceneState.parentScene().displayCamera()->snapshot()._eye, nearTreeRange};
                    lights.invalidateShadowLayers(bounds, 1u, LightType::POINT, nearBounds);
                    lights.invalidateShadowLayers(bounds, 1u, LightType::SPOT, nearBounds);
                }
            }

            const SceneRenderState& renderState = sceneState.renderState();

            const F32 sceneRenderRange = renderState.generalVisibility();
            const F32 sceneGrassDistance = std::min( renderState.grassVisibility(), sceneRenderRange );
            const F32 sceneTreeDistance = std::min( renderState.treeVisibility(), sceneRenderRange );
            _grassDistance = sceneGrassDistance;
            _treeDistance = sceneTreeDistance;
            // The terrain's tint fades in where the grass thins out
            const GrassGroundBlendSettings& groundBlend = _descriptor.grassGroundBlend;
            if ( sceneGrassDistance > 0.f )
            {
                _descriptor.parentTerrain->coverageTintFade( groundBlend._tintStart * sceneGrassDistance,
                                                             std::max( groundBlend._tintEnd * sceneGrassDistance, groundBlend._tintStart * sceneGrassDistance + 1.f ) );
            }
            else
            {
                // No grass is drawn, so the ground keeps its own colour
                _descriptor.parentTerrain->coverageTintFade( F32_MAX, F32_MAX );
            }

            RenderingComponent* rComp = sgn->get<RenderingComponent>();
            const F32 chunkDistance = instance->_drawState.requiredRenderRange( sceneGrassDistance, sceneTreeDistance );
            if ( !COMPARE( chunkDistance, rComp->renderRange().max ) )
            {
                rComp->setMaxRenderRange( chunkDistance );
            }
            for ( size_t mesh = 0u; mesh < instance->_treeRanges.size(); ++mesh )
            {
                const VegetationTreeRange& range = instance->_treeRanges[mesh];
                if ( range._parentNode == nullptr )
                {
                    continue;
                }
                const F32 meshDistance = VegetationTreeMeshDistance( sceneTreeDistance, _descriptor.treeDrawDistances[mesh] );
                RenderingComponent* treeRoot = range._parentNode->get<RenderingComponent>();
                if ( treeRoot == nullptr || !COMPARE( meshDistance, treeRoot->renderRange().max ) )
                {
                    ForEachTreeRenderingComponent( *range._parentNode, [meshDistance]( RenderingComponent& treeComponent )
                    {
                        treeComponent.setMaxRenderRange( meshDistance );
                    } );
                }
            }
        }

        SceneNode::sceneUpdate( deltaTimeUS, sgn, sceneState );
    }

    void Vegetation::buildDrawCommands( SceneGraphNode* sgn, GenericDrawCommandContainer& cmdsOut )
    {
        VegetationInstance* instance = findInstance( sgn->dataFlag() );
        // Trees draw through their own nodes. A terrain without grass has no grass buffer to bind.
        if ( instance == nullptr || instance->_drawState._grassInstanceCount == 0u )
        {
            return;
        }

        GenericDrawCommand& cmd = cmdsOut.emplace_back();
        toggleOption( cmd, CmdRenderOptions::RENDER_INDIRECT );
        cmd._sourceBuffers = _buffer->handles().data();
        cmd._sourceBuffersCount = _buffer->handles().size();
        cmd._cmd.instanceCount = instance->_drawState._grassInstanceCount;
        cmd._cmd.indexCount = to_U32( _buffer->getPartitionIndexCount(_lodPartitions[0]) );
        cmd._cmd.firstIndex = to_U32( _buffer->getPartitionOffset(_lodPartitions[0]) );

        RenderingComponent* rComp = sgn->get<RenderingComponent>();
        // Every LoD slot needs a range: an unset slot draws the command's full range, i.e. every billboard plane.
        U16 partition = _lodPartitions[0];
        for ( U8 i = 0u; i < RenderingComponent::MAX_LOD_LEVEL; ++i )
        {
            if ( i < _lodPartitions.size() && _lodPartitions[i] != U16_MAX )
            {
                partition = _lodPartitions[i];
            }
            rComp->setLoDIndexOffset( i, _buffer->getPartitionOffset( partition ), _buffer->getPartitionIndexCount( partition ) );
        }

        SceneNode::buildDrawCommands( sgn, cmdsOut );
    }

    namespace
    {
        FORCE_INLINE U8 BestIndex( const UColour4& in ) noexcept
        {
            U8 maxValue = 0;
            U8 bestIndex = 0;
            for ( U8 i = 0; i < 4; ++i )
            {
                if ( in[i] > maxValue )
                {
                    maxValue = in[i];
                    bestIndex = i;
                }
            }

            return bestIndex;
        }

        FORCE_INLINE bool ScaleAndCheckBounds( const float2 chunkPos, const float2 chunkSize, float2& point ) noexcept
        {
            if ( point.x > -chunkSize.x && point.x < chunkSize.x &&
                 point.y > -chunkSize.y && point.y < chunkSize.y )
            {
                // [-chunkSize, chunkSize] to [0, chunkSize]
                point = (point + chunkSize) * 0.5f;
                point += chunkPos;
                return true;
            }

            return false;
        }
    };

    VegetationInstance* Vegetation::findInstance( const U32 chunkID )
    {
        {
            SharedLock<SharedMutex> r_lock( _instanceLock );
            for ( const auto& [id, instance] : _instances )
            {
                if ( id == chunkID )
                {
                    return instance;
                }
            }
        }

        Console::errorfn( LOCALE_STR( "ERROR_VEGETATION_MISSING_CHUNK" ), chunkID );
        return nullptr;
    }

    std::string_view Vegetation::treeMeshAt( const U32 chunkID, const float3& point )
    {
        const VegetationInstance* instance = findInstance( chunkID );
        const std::optional<size_t> trunk  = instance != nullptr ? NearestTrunk( instance->_trunkColliders, point ) : std::nullopt;
        return trunk.has_value() ? std::string_view{ _treeMeshNames[instance->_trunkMeshes[*trunk]].c_str() } : std::string_view{};
    }

    void Vegetation::registerInstance( const U32 chunkID, VegetationInstance* instance )
    {
        LockGuard<SharedMutex> w_lock(_instanceLock);
        for ( auto&[id, vegInstance] : _instances)
        {
            if ( id == chunkID)
            {
                vegInstance = instance;
                return;
            }
        }

        _instances.emplace_back(chunkID, instance);
    }

    void Vegetation::unregisterInstance( const U32 chunkID )
    {
        LockGuard<SharedMutex> w_lock( _instanceLock );
        dvd_erase_if(_instances, [chunkID]( const auto& entry ){ return entry.first == chunkID; });
    }

    VegetationInstance::VegetationInstance( PlatformContext& context, const Handle<Vegetation> parent, TerrainChunk* chunk )
        : PlatformContextComponent(context)
        , _parent( parent )
        , _chunk( chunk )
    {
        Get(_parent)->registerInstance( _chunk->id(), this);
    }

    VegetationInstance::~VegetationInstance()
    {
        Get( _parent )->unregisterInstance( _chunk->id() );
    }

    bool Vegetation::everyChunkCached( const Configuration& config, const bool trees ) const
    {
        if ( !config.debug.cache.enabled || !config.debug.cache.vegetation )
        {
            return false;
        }
        if ( !trees && !VegetationGrassCachesUsable( _descriptor.placementRules, config.debug.renderFilter.treeInstances ) )
        {
            return false;
        }
        const Terrain& terrain = *_descriptor.parentTerrain;
        const U64 placementHash = trees ? TreePlacementHash( _descriptor, _descriptor.placementRules, terrain.descriptor() ) : GrassPlacementHash( _descriptor );
        for ( const TerrainChunk* chunk : terrain.terrainChunks() )
        {
            const string fileName = trees ? TreeCacheFileName( terrain.resourceName().c_str(), resourceName().c_str(), chunk->id(), placementHash )
                                          : GrassCacheFileName( terrain.resourceName().c_str(), resourceName().c_str(), chunk->id(), placementHash );
            if ( !fileExists( Paths::g_terrainCacheLocation, fileName ) )
            {
                return false;
            }
        }
        return true;
    }

    std::shared_ptr<const VegetationPlacementFields> Vegetation::measurePlacementFields( TaskPool* pool ) const
    {
        constexpr U16 FIELD_SIZE = Config::Terrain::ENVIRONMENT_FIELD_SIZE;

        const D64 startTime = Time::App::ElapsedMilliseconds();
        const VegetationPlacementRules& rules = _descriptor.placementRules;
        std::shared_ptr<VegetationPlacementFields> fields = std::make_shared<VegetationPlacementFields>();
        fields->_treeRules = TreeRulesByMesh( rules, _descriptor.treeMeshes.size() );
        fields->_terrain   = _descriptor.parentTerrain->environmentFields( rules._fields, pool );
        if ( rules.readsRock() )
        {
            // Sampled even when no map could be read: a response without a field is skipped, not read as bare of rock
            fields->_rock = SampleRockMaps( _placementMaps._rocks, FIELD_SIZE );
        }
        if ( rules.thinsTrees() && _placementMaps._forestMask != nullptr )
        {
            ScalarField habitat;
            if ( rules._forest._habitatPush > 0.f )
            {
                const std::array<F32, MAX_PLACEMENT_TREE_RULES> densities = LayerDensities( fields->_treeRules, _descriptor.treeDensities, TreeLayer::TREES );
                habitat = BuildBestHabitat( fields->_treeRules, densities, fields->grids(), FIELD_SIZE, FIELD_SIZE );
            }
            const BoundingBox& bounds = _descriptor.parentTerrain->getBounds();
            const float2 texelSize{ (bounds._max.x - bounds._min.x) / FIELD_SIZE, (bounds._max.z - bounds._min.z) / FIELD_SIZE };
            fields->_forest = BuildForestFields( SampleForestMask( *_placementMaps._forestMask, rules._forest._channelMask, FIELD_SIZE ),
                                                 texelSize,
                                                 rules._forest,
                                                 &habitat );
        }
        fields->_trees = BuildTreeSuitability( fields->_treeRules, fields->grids(), FIELD_SIZE, FIELD_SIZE );
        Console::printfn( LOCALE_STR( "LOG_VEGETATION_MEASURED_TERRAIN_AND_FOREST" ), resourceName().c_str(), Time::App::ElapsedMilliseconds() - startTime );
        return fields;
    }

    ScalarField Vegetation::measureCanopy()
    {
        constexpr U16 FIELD_SIZE = Config::Terrain::ENVIRONMENT_FIELD_SIZE;

        const VegetationPlacementRules& rules = _descriptor.placementRules;
        const BoundingBox& bounds = _descriptor.parentTerrain->getBounds();
        const float2 texelSize{ (bounds._max.x - bounds._min.x) / FIELD_SIZE, (bounds._max.z - bounds._min.z) / FIELD_SIZE };

        vector<TreeCrown> crowns;
        {
            SharedLock<SharedMutex> r_lock( _instanceLock );
            for ( const auto& [chunkID, instance] : _instances )
            {
                for ( const VegetationData& tree : instance->_treeCandidates )
                {
                    // A tree smaller than its mesh's scale has a crown that much smaller
                    const U32 mesh = to_U32( tree._data.x );
                    const F32 meshScale = _descriptor.treeScales[mesh];
                    const F32 radius = meshScale > 0.f ? rules.crownRadius( mesh ) * tree._positionAndScale.w / meshScale : 0.f;
                    if ( radius > 0.f )
                    {
                        crowns.push_back( TreeCrown{ ._position = float2{ tree._positionAndScale.x - bounds._min.x, tree._positionAndScale.z - bounds._min.z }, ._radius = radius } );
                    }
                }
            }
        }
        return BuildCanopyField( FIELD_SIZE, FIELD_SIZE, texelSize, crowns );
    }

    std::shared_ptr<const GrassSuitability> Vegetation::measureGrassSuitability( const VegetationPlacementFields& fields )
    {
        constexpr U16 FIELD_SIZE = Config::Terrain::ENVIRONMENT_FIELD_SIZE;

        const D64 startTime = Time::App::ElapsedMilliseconds();
        const VegetationPlacementRules& rules = _descriptor.placementRules;

        PlacementFieldGrids grids = fields.grids();
        ScalarField canopy;
        if ( (rules.grassFields() & PlacementFieldBit( PlacementField::CANOPY )) != 0u )
        {
            canopy = measureCanopy();
            grids[to_base( PlacementField::CANOPY )] = &canopy;
        }

        std::shared_ptr<const GrassSuitability> suitability = std::make_shared<const GrassSuitability>( BuildGrassSuitability( rules._grass, grids, FIELD_SIZE, FIELD_SIZE ) );
        Console::printfn( LOCALE_STR( "LOG_VEGETATION_ANSWERED_GRASS_RULES" ), resourceName().c_str(), Time::App::ElapsedMilliseconds() - startTime );
        return suitability;
    }

    void Vegetation::preparePlacement( PlatformContext& context, VegetationPlacementMaps maps )
    {
        _placementMaps = MOV( maps );

        const VegetationPlacementRules& rules = _descriptor.placementRules;
        if ( !rules._enabled )
        {
            return;
        }

        const Configuration& config = context.config();
        const bool treesReadThem = config.debug.renderFilter.treeInstances && !everyChunkCached( config, true );
        const bool grassReadsThem = config.debug.renderFilter.grassInstances && rules.readsGrassSuitability() && !everyChunkCached( config, false );
        if ( !treesReadThem && !grassReadsThem )
        {
            return;
        }

        // Measured outside the lock: nothing places chunks yet, and the pool's tasks must not wait behind it
        std::shared_ptr<const VegetationPlacementFields> fields = measurePlacementFields( &context.taskPool( TaskPoolType::HIGH_PRIORITY ) );
        LockGuard<Mutex> lock( _placementFieldsLock );
        _placementFields = MOV( fields );
    }

    void Vegetation::prepareGrassPlacement( PlatformContext& context )
    {
        const Configuration& config = context.config();
        if ( !_descriptor.placementRules.readsGrassSuitability() || !config.debug.renderFilter.grassInstances || everyChunkCached( config, false ) )
        {
            return;
        }

        const std::shared_ptr<const VegetationPlacementFields> fields = placementFields();
        std::shared_ptr<const GrassSuitability> suitability = measureGrassSuitability( *fields );
        LockGuard<Mutex> lock( _placementFieldsLock );
        _grassSuitability = MOV( suitability );
    }

    std::shared_ptr<const VegetationPlacementFields> Vegetation::placementFields()
    {
        LockGuard<Mutex> lock( _placementFieldsLock );
        if ( _placementFields == nullptr )
        {
            // On this thread alone: a pool worker that holds the lock must not wait on the pool
            _placementFields = measurePlacementFields( nullptr );
        }
        return _placementFields;
    }

    std::shared_ptr<const GrassSuitability> Vegetation::grassSuitability()
    {
        const std::shared_ptr<const VegetationPlacementFields> fields = placementFields();
        LockGuard<Mutex> lock( _placementFieldsLock );
        if ( _grassSuitability == nullptr )
        {
            _grassSuitability = measureGrassSuitability( *fields );
        }
        return _grassSuitability;
    }

    void Vegetation::releasePlacementFields()
    {
        _placementMaps = {};
        LockGuard<Mutex> lock( _placementFieldsLock );
        _placementFields.reset();
        _grassSuitability.reset();
    }

    std::optional<ManualCollider> BuildTrunkCollider( const VegetationData& placement, const float2 dimensions ) noexcept
    {
        // Trees stand upright and only spin about Y, which leaves an upright capsule unchanged
        const float4& base       = placement._positionAndScale;
        const F32     radius     = dimensions.x * base.w;
        const F32     halfHeight = dimensions.y * base.w * 0.5f;
        if ( radius <= 0.f || halfHeight <= radius || !std::isfinite( radius ) || !std::isfinite( halfHeight ) ||
             !std::isfinite( base.x ) || !std::isfinite( base.z ) || !std::isfinite( base.y + 2.f * halfHeight ) )
        {
            return std::nullopt;
        }
        return ManualCollider{ float3{ base.x, base.y + halfHeight, base.z }, radius, halfHeight - radius };
    }

    std::optional<size_t> NearestTrunk( const std::span<const ManualCollider> trunks, const float3& point ) noexcept
    {
        std::optional<size_t> nearest;
        F32 smallest = std::numeric_limits<F32>::max();
        for ( size_t i = 0u; i < trunks.size(); ++i )
        {
            const ManualCollider& trunk = trunks[i];
            const F32 up = std::clamp( point.y - trunk._centre.y, -trunk._halfCylinderHeight, trunk._halfCylinderHeight );
            const F32 distance = std::abs( ( point - trunk._centre - WORLD_Y_AXIS * up ).length() - trunk._radius );
            if ( distance < smallest )
            {
                smallest = distance;
                nearest  = i;
            }
        }
        return nearest;
    }

    void UpdateTrunkColliders( RigidBodyComponent& body, const std::span<const ManualCollider> trunks,
                               const std::span<const WaterBodyData> waterBodies )
    {
        auto dryTrunks = trunks | std::views::filter( [waterBodies]( const ManualCollider& trunk )
        {
            float3 treeBase = trunk._centre;
            treeBase.y -= trunk._halfCylinderHeight + trunk._radius;
            return std::ranges::none_of( waterBodies, [&treeBase]( const WaterBodyData& water )
            {
                return PointInsideWater( water, treeBase );
            } );
        } );
        if ( std::ranges::equal( dryTrunks, body.manualColliders() ) )
        {
            return;
        }

        vector<ManualCollider> colliders;
        colliders.reserve( trunks.size() );
        for ( const ManualCollider& trunk : dryTrunks )
        {
            colliders.push_back( trunk );
        }
        body.manualColliders( MOV( colliders ) );
    }

    vector<U32> PackVegetationChunks( const std::span<const U32> placedCounts, const U32 elementAlignment )
    {
        vector<U32> bases( placedCounts.size() + 1u, 0u );
        size_t next = 0u;
        for ( size_t i = 0u; i < placedCounts.size(); ++i )
        {
            bases[i] = to_U32( next );
            next = Util::GetAlignmentCorrected( next + placedCounts[i], to_size( elementAlignment ) );
        }
        DIVIDE_ASSERT( next <= U32_MAX, "A terrain's vegetation outgrew the element indices of its buffers" );
        bases.back() = to_U32( next );
        return bases;
    }

    U32 VegetationChunkAlignment( const size_t offsetAlignment ) noexcept
    {
        const size_t bytes = std::max( offsetAlignment, size_t{ 1u } );
        return to_U32( bytes / std::gcd( bytes, sizeof( VegetationData ) ) );
    }

    void ThinVegetation( vector<VegetationData>& instances, const D64 share )
    {
        size_t index = 0u;
        erase_if( instances, [&index, share]( const VegetationData& )
        {
            const D64 before = std::floor( to_D64( index ) * share );
            return std::floor( to_D64( ++index ) * share ) == before;
        } );
    }

    U32 Vegetation::grassChunkBase( const U32 chunkID ) const
    {
        DIVIDE_ASSERT( to_size( chunkID ) + 1u < _grassChunkBases.size(), "Grass chunk has no place in the grass buffers" );
        return _grassChunkBases[chunkID];
    }

    U32 Vegetation::treeChunkBase( const U32 chunkID ) const
    {
        DIVIDE_ASSERT( to_size( chunkID ) + 1u < _treeChunkBases.size(), "Tree chunk has no place in the tree buffers" );
        return _treeChunkBases[chunkID];
    }

    void Vegetation::takeCensus()
    {
        const BoundingBox& bounds = _descriptor.parentTerrain->getBounds();
        const float2 origin{ bounds._min.x, bounds._min.z };
        const float2 size{ bounds._max.x - bounds._min.x, bounds._max.z - bounds._min.z };
        if ( size.x <= 0.f || size.y <= 0.f )
        {
            return;
        }

        const U8 treeMeshes = to_U8( std::min( _descriptor.treeMeshes.size(), MAX_VEGETATION_TREE_MESHES ) );
        std::shared_ptr<VegetationCensus> census = std::make_shared<VegetationCensus>( treeMeshes, MAX_GRASS_BILLBOARD_LAYERS );
        {
            SharedLock<SharedMutex> r_lock( _instanceLock );
            for ( const auto& [chunkID, instance] : _instances )
            {
                for ( const VegetationData& tree : instance->_treeCandidates )
                {
                    census->add( VegetationPlacementKind::TREES, to_U8( tree._data.x ), (tree._positionAndScale.xz() - origin) / size );
                }
                for ( const VegetationData& clump : instance->_grassCandidates )
                {
                    census->add( VegetationPlacementKind::GRASS, to_U8( clump._data.x ), (clump._positionAndScale.xz() - origin) / size );
                }
            }
        }

        string treesByMesh;
        for ( U8 mesh = 0u; mesh < treeMeshes; ++mesh )
        {
            treesByMesh.append( Util::StringFormat( "{}{}", mesh == 0u ? "" : ", ", census->total( VegetationPlacementKind::TREES, 1u << mesh ) ) );
        }
        Console::printfn( LOCALE_STR( "LOG_VEGETATION_PLACED" ),
                          resourceName().c_str(),
                          census->total( VegetationPlacementKind::TREES ),
                          treesByMesh.c_str(),
                          census->total( VegetationPlacementKind::GRASS ) );

        LockGuard<Mutex> lock( _placementFieldsLock );
        _census = MOV( census );
    }

    vector<PlantFoot> Vegetation::plantFeet()
    {
        vector<PlantFoot> feet;
        SharedLock<SharedMutex> r_lock( _instanceLock );
        for ( const auto& [chunkID, instance] : _instances )
        {
            for ( const VegetationData& plant : instance->_treeCandidates )
            {
                const U32 mesh      = to_U32( plant._data.x );
                const F32 meshScale = std::max( std::abs( _descriptor.treeScales[mesh] ), EPSILON_F32 );
                feet.push_back( PlantFoot
                {
                    ._position = plant._positionAndScale.xyz,
                    ._growth   = plant._positionAndScale.w / meshScale,
                    ._mesh     = _descriptor.treeMeshNumbers[mesh]
                } );
            }
        }
        return feet;
    }

    void Vegetation::shadeGround()
    {
        constexpr U16 FIELD_SIZE = Config::Terrain::ENVIRONMENT_FIELD_SIZE;
        constexpr U16 NEIGHBOUR_TEXELS = 3u;

        // Sky light also comes in from the side, so the shade fades out past the crowns
        ScalarField shade = measureCanopy();
        BlurField( shade, 1u );
        BlurField( shade, 1u );
        if ( std::ranges::all_of( shade.texels(), []( const F32 texel ) { return texel <= 0.f; } ) )
        {
            return;
        }

        vector<U8> texels( shade.texels().size() );
        std::ranges::transform( shade.texels(), texels.begin(), []( const F32 texel )
        {
            return to_U8( std::lround( CANOPY_SHADE_OPENNESS( texel ) * 255.f ) );
        } );
        const Handle<Texture> map = _descriptor.parentTerrain->skyOpenness( texels, FIELD_SIZE, LOCALE_TEXT( "VEGETATION_CANOPY_SHADE" ) );
        if ( map == INVALID_HANDLE<Texture> )
        {
            Console::warnfn( LOCALE_STR( "WARN_VEGETATION_COULD_NOT_SHADE_GROUND" ), _descriptor.name.c_str() );
            return;
        }
        _skyOpennessMap = GetResourceRef( map );
        {
            ResourcePtr<Material> grass = Get( _vegetationMaterial );
            Handle<Texture> grassMap = GetResourceRef( map );
            if ( grass->setTexture( TextureSlot::ROUGHNESS, grassMap, TerrainFieldSampler(), TextureOperation::NONE, true ) )
            {
                _descriptor.parentTerrain->addSkyOpennessDefines( *grass );
            }
            else
            {
                DestroyResource( grassMap );
            }
        }

        ScalarField closure = shade;
        BlurField( closure, NEIGHBOUR_TEXELS );
        BlurField( closure, NEIGHBOUR_TEXELS );

        // Species are whole numbers, so the shade fits in the fraction
        constexpr F32 LARGEST_FRACTION = 0.99f;
        const BoundingBox& bounds = _descriptor.parentTerrain->getBounds();
        const float2 origin{ bounds._min.x, bounds._min.z };
        const float2 size{ bounds._max.x - bounds._min.x, bounds._max.z - bounds._min.z };
        const VegetationPlacementRules& rules = _descriptor.placementRules;
        constexpr F32 NEIGHBOUR_WIDTH = ( 2.f * NEIGHBOUR_TEXELS + 1.f ) / FIELD_SIZE;
        const F32 neighbourhood = NEIGHBOUR_WIDTH * size.x * NEIGHBOUR_WIDTH * size.y;
        LockGuard<SharedMutex> w_lock( _instanceLock );
        for ( const auto& [chunkID, instance] : _instances )
        {
            for ( VegetationData& plant : instance->_treeCandidates )
            {
                const U32 mesh = to_U32( plant._data.x );
                const float2 uv = ( plant._positionAndScale.xz() - origin ) / size;
                const bool isUndergrowth = rules.layer( mesh ) == TreeLayer::UNDERGROWTH;
                const F32 crownRadius = rules.crownRadius( mesh ) * plant._positionAndScale.w / std::max( _descriptor.treeScales[mesh], EPSILON_F32 );
                plant._data.x += LARGEST_FRACTION * ( isUndergrowth ? shade.sample( uv ) : NeighbourShade( closure.sample( uv ), crownRadius, neighbourhood ) );
            }
        }
    }

    std::shared_ptr<const VegetationCensus> Vegetation::census()
    {
        LockGuard<Mutex> lock( _placementFieldsLock );
        return _census;
    }

    vector<U32> Vegetation::packInstances( const VegetationPlacementKind kind )
    {
        const auto candidatesOf = [kind]( VegetationInstance& instance ) -> vector<VegetationData>&
        {
            return kind == VegetationPlacementKind::TREES ? instance._treeCandidates : instance._grassCandidates;
        };
        const DeviceInformation& device = GFXDevice::GetDeviceInformation();
        const U32 alignment     = VegetationChunkAlignment( device._offsetAlignmentBytesSSBO );
        const size_t capacity   = device._maxSizeBytesSSBO / sizeof( VegetationData );
        const size_t chunkCount = _descriptor.parentTerrain->terrainChunks().size();

        const auto pack = [&]()
        {
            vector<U32> counts( chunkCount, 0u );
            for ( const auto& [chunkID, instance] : _instances )
            {
                DIVIDE_ASSERT( chunkID < chunkCount );
                counts[chunkID] = to_U32( candidatesOf( *instance ).size() );
            }
            return PackVegetationChunks( counts, alignment );
        };

        LockGuard<SharedMutex> w_lock( _instanceLock );
        vector<U32> bases = pack();
        const size_t padding = chunkCount * alignment;
        if ( bases.back() > capacity && capacity > padding )
        {
            const bool trees = kind == VegetationPlacementKind::TREES;
            Console::errorfn( trees ? LOCALE_STR( "ERROR_VEGETATION_TOO_MANY_TREES" ) : LOCALE_STR( "ERROR_VEGETATION_TOO_MANY_GRASS_CLUMPS" ),
                              resourceName().c_str(), bases.back(), capacity );
            for ( const auto& [chunkID, instance] : _instances )
            {
                ThinVegetation( candidatesOf( *instance ), to_D64( capacity - padding ) / bases.back() );
                if ( trees && _descriptor.hasTrunkCollision() )
                {
                    instance->buildTrunkColliders();
                }
            }
            bases = pack();
        }
        return bases;
    }

    void Vegetation::allocateInstanceBuffers( PlatformContext& context )
    {
        DIVIDE_ASSERT( _grassData == nullptr && _treeData == nullptr, "The instance buffers are created once per load" );

        const size_t chunkCount = _descriptor.parentTerrain->terrainChunks().size();
        _grassChunkBases = packInstances( VegetationPlacementKind::GRASS );
        _treeChunkBases  = packInstances( VegetationPlacementKind::TREES );

        if ( const U32 clumps = _grassChunkBases.back(); clumps > 0u )
        {
            _grassData          = CreateInstanceBuffer( context.gfx(), "Grass_data", clumps );
            _grassDrawData      = CreateInstanceBuffer( context.gfx(), "Grass_draw_data", clumps );
            _grassVisibleCounts = CreateVisibleCountBuffer( context.gfx(), "Grass_visible_counts", chunkCount );
        }
        if ( const U32 trees = _treeChunkBases.back(); trees > 0u )
        {
            _treeData          = CreateInstanceBuffer( context.gfx(), "Tree_data", trees );
            _treeDrawData      = CreateInstanceBuffer( context.gfx(), "Tree_draw_data", trees );
            _treeVisibleCounts = CreateVisibleCountBuffer( context.gfx(), "Tree_visible_counts", chunkCount * MAX_VEGETATION_TREE_MESHES );
        }

        constexpr D64 instanceMiB = 2. * sizeof( VegetationData ) / (1024. * 1024.);
        Console::printfn( LOCALE_STR( "LOG_VEGETATION_INSTANCE_BUFFER_SIZES" ),
                          resourceName().c_str(), _grassChunkBases.back(), _grassChunkBases.back() * instanceMiB,
                          _treeChunkBases.back(), _treeChunkBases.back() * instanceMiB, chunkCount );
    }

    void VegetationInstance::placeGrass()
    {
        if ( context().config().debug.renderFilter.grassInstances )
        {
            _grassCandidates = computeTransforms( false );
        }
    }

    void VegetationInstance::placeTrees()
    {
        ResourcePtr<Vegetation> parentPtr = Get(_parent);
        _drawState = {};

        bool hasEnabledTrees = false;
        for ( size_t i = 0u; i < parentPtr->_treeMeshNames.size(); ++i )
        {
            hasEnabledTrees |= parentPtr->_descriptor.treeDensities[i] > 0.f;
        }
        const bool renderTrees = context().config().debug.renderFilter.treeInstances;
        const bool collide     = parentPtr->_descriptor.hasTrunkCollision();
        if ( hasEnabledTrees && ( renderTrees || collide ) )
        {
            _treeCandidates = computeTransforms( true );
            if ( collide )
            {
                buildTrunkColliders();
            }
            if ( !renderTrees )
            {
                _treeCandidates.clear();
            }
        }
    }

    void VegetationInstance::buildTrunkColliders()
    {
        ResourcePtr<Vegetation> parent = Get( _parent );
        const auto& dimensions = parent->_descriptor.trunkDimensions;
        _trunkColliders.clear();
        _trunkMeshes.clear();
        _trunkColliders.reserve( _treeCandidates.size() );
        _trunkMeshes.reserve( _treeCandidates.size() );
        for ( const VegetationData& entry : _treeCandidates )
        {
            const U8 mesh = to_U8( entry._data.x );
            if ( const auto collider = BuildTrunkCollider( entry, dimensions[mesh] ) )
            {
                _trunkColliders.push_back( *collider );
                _trunkMeshes.push_back( mesh );
            }
        }
    }

    vector<VegetationData> VegetationInstance::growTreesByRules() const
    {
        ResourcePtr<Vegetation> parent = Get( _parent );
        const VegetationDescriptor& descriptor = parent->_descriptor;
        const VegetationPlacementRules& rules = descriptor.placementRules;
        const std::shared_ptr<const VegetationPlacementFields> fields = parent->placementFields();
        const std::array<F32, MAX_PLACEMENT_TREE_RULES> treeDensities = LayerDensities( fields->_treeRules, descriptor.treeDensities, TreeLayer::TREES );
        const std::array<F32, MAX_PLACEMENT_TREE_RULES> undergrowthDensities = LayerDensities( fields->_treeRules, descriptor.treeDensities, TreeLayer::UNDERGROWTH );
        const std::span<const PlacementExclusionMap> exclusionMaps{ parent->_placementMaps._exclusions };

        const Terrain& terrain = _chunk->parent();
        const BoundingBox& terrainBounds = terrain.getBounds();
        const float2 terrainMin{ terrainBounds._min.x, terrainBounds._min.z };
        const float2 terrainSize{ terrainBounds._max.x - terrainBounds._min.x, terrainBounds._max.z - terrainBounds._min.z };
        const auto treeMapSize = descriptor.treeMap->dimensions( 0u, 0u );

        // Exclusion is absolute: no map, rule or roll can grow anything on ground this turns down
        const auto open = [&]( const float2 uv )
        {
            return uv.x >= 0.f && uv.y >= 0.f && uv.x <= 1.f && uv.y <= 1.f && !PlacementExcluded( exclusionMaps, uv, terrainSize, true );
        };
        const auto growTreeAt = [&]( const TreeCandidate& candidate ) -> std::optional<TreeGrowth>
        {
            const float2 uv = (candidate._position - terrainMin) / terrainSize;
            if ( !open( uv ) || rules.submerges( terrain.getVert( uv.x, uv.y, true )._position.y ) )
            {
                return std::nullopt;
            }
            const UColour4 colour = descriptor.treeMap->getColour( to_I32( uv.x * (treeMapSize.width - 1u) ), to_I32( uv.y * (treeMapSize.height - 1u) ) );
            const U8 painted = colour[BestIndex( colour )];
            if ( painted == 0u )
            {
                return std::nullopt;
            }
            return GrowTree( fields->_treeRules,
                             fields->_trees,
                             treeDensities,
                             candidate,
                             TreeSite{ ._uv          = uv,
                                       ._forestShare = fields->_forest._forest.empty() ? 1.f : fields->_forest._forest.sample( uv ),
                                       ._paintedSize = (to_F32( painted ) + 1.f) / 256.f } );
        };

        const auto growUndergrowthAt = [&]( const TreeCandidate& candidate ) -> std::optional<TreeGrowth>
        {
            const float2 uv = (candidate._position - terrainMin) / terrainSize;
            if ( !open( uv ) )
            {
                return std::nullopt;
            }
            return GrowUndergrowth( fields->_treeRules,                                                    //rules
                                    fields->_trees,                                                        //suitability
                                    undergrowthDensities,                                                  //densities
                                    candidate,                                                             //candidate
                                    uv,                                                                    //uv
                                    rules.waterDepth( terrain.getVert( uv.x, uv.y, true )._position.y ) ); //waterDepth
        };

        const float4 chunk = _chunk->getOffsetAndSize();
        const vector<PlacedTree> trees = PlaceTreeLayers( fields->_treeRules,       //rules
                                                          rules._treeLayout,        //treeLayout
                                                          rules._undergrowthLayout, //undergrowthLayout
                                                          descriptor.placementSeed, //terrainSeed
                                                          chunk.xy,                 //regionMin
                                                          chunk.xy + chunk.zw,      //regionMax
                                                          growTreeAt,               //growTreeAt
                                                          growUndergrowthAt );      //growUndergrowthAt
        vector<VegetationData> instances;
        instances.reserve( trees.size() );
        for ( const PlacedTree& tree : trees )
        {
            const U32 mesh = tree._growth._mesh;
            const float2 uv = (tree._candidate._position - terrainMin) / terrainSize;
            const Angle::RADIANS_F spin = Angle::to_RADIANS( Angle::DEGREES_F( tree._candidate.random( Config::Vegetation::TREE_SPIN_SALT ).unit() * 360.f ) );
            quatf modelRotation;
            modelRotation.fromEuler( Angle::to_RADIANS( vec3<Angle::DEGREES_F>( descriptor.treeRotations[mesh] ) ) );

            const TreePlacementRule& rule = fields->_treeRules[mesh];
            const Terrain::Vert ground    = terrain.getVert( uv.x, uv.y, true );
            const quatf tilt              = UndergrowthTilt( ground._normal, rule._align );
            const float3 position         = ground._position - (tilt * WORLD_Y_AXIS) * (rule._sink * tree._growth._size);

            VegetationData& instance = instances.emplace_back();
            instance._positionAndScale.set( position, tree._growth._size * descriptor.treeScales[mesh] );
            instance._orientationQuat = (tilt * VegetationTreeOrientation( modelRotation, spin ))._elements;
            instance._data.set( to_F32( mesh ), 0.f, 1.f, 1.f );
        }
        return instances;
    }

    vector<VegetationData> VegetationInstance::computeTransforms( const bool treeData )
    {
        const U32 ID = _chunk->id();

        ResourcePtr<Vegetation> parent = Get(_parent);
        const VegetationDescriptor& descriptor = parent->_descriptor;
        const string cacheFileName = treeData
            ? TreeCacheFileName( _chunk->parent().resourceName().c_str(), parent->resourceName().c_str(), ID, TreePlacementHash( descriptor, descriptor.placementRules, _chunk->parent().descriptor() ) )
            : GrassCacheFileName( _chunk->parent().resourceName().c_str(), parent->resourceName().c_str(), ID, GrassPlacementHash( descriptor ) );
        Console::printfn( Locale::Get( treeData ? _ID( "CREATE_TREE_START" ) : _ID( "CREATE_GRASS_BEGIN" ) ), ID );

        const U16 cacheVersion = treeData ? TREE_CACHE_VERSION : GRASS_CACHE_VERSION;
        const size_t maxInstances = treeData ? parent->_maxTreeInstances : parent->_maxGrassInstances;
        // Neither read nor written by grass placed without the trees its rules answer to
        const bool treesPlaced = context().config().debug.renderFilter.treeInstances;
        const bool cacheUsable = treeData || VegetationGrassCachesUsable( descriptor.placementRules, treesPlaced );
        const bool cacheEnabled = context().config().debug.cache.enabled && context().config().debug.cache.vegetation && cacheUsable;
        vector<VegetationData> container;

        ByteBuffer chunkCache;
        bool cacheValid = false;
        std::call_once( parent->_placementSourceHashOnce, [&]()
        {
            parent->_placementSourceHash = PlacementSourceHash( descriptor, _chunk->parent(), parent->_placementMaps );
        } );
        const U64 sourceHash = parent->_placementSourceHash;
        constexpr size_t headerSize = sizeof( U16 ) + sizeof( U64 ) + sizeof( size_t );
        if ( cacheEnabled && fileExists( Paths::g_terrainCacheLocation, cacheFileName ) )
        {
            const ResourcePath cachePath = Paths::g_terrainCacheLocation / cacheFileName;
            U64 cacheFileSize = 0u;
            const FileError fileError = fileSize( cachePath, cacheFileSize );
            const size_t maxCacheSize = headerSize + maxInstances * sizeof( VegetationData ) + 1u;
            if ( fileError == FileError::NONE && cacheFileSize >= headerSize && cacheFileSize <= maxCacheSize &&
                 chunkCache.loadFromFile( Paths::g_terrainCacheLocation, cacheFileName, 0u ) &&
                 chunkCache.storageSize() >= headerSize && chunkCache.storageSize() <= maxCacheSize )
            {
                U16 version = 0u;
                U64 storedSourceHash = 0u;
                size_t containerSize = 0u;
                chunkCache >> version;
                chunkCache >> storedSourceHash;
                chunkCache >> containerSize;
                if ( version == cacheVersion && storedSourceHash == sourceHash && containerSize <= maxInstances )
                {
                    const size_t dataSize = headerSize + containerSize * sizeof( VegetationData );
                    const size_t storedSize = chunkCache.storageSize();
                    const bool hasTrailer = storedSize == dataSize + 1u &&
                                            to_U8( chunkCache[dataSize] ) == ByteBuffer::BUFFER_FORMAT_VERSION;
                    const bool implicitTrailer = storedSize == dataSize &&
                                                 to_U8( chunkCache[dataSize - 1u] ) == ByteBuffer::BUFFER_FORMAT_VERSION;
                    cacheValid = hasTrailer || implicitTrailer;
                    if ( cacheValid )
                    {
                        container.resize( containerSize );
                        if ( !container.empty() )
                        {
                            chunkCache.read( reinterpret_cast<Byte*>( container.data() ), sizeof( VegetationData ) * container.size() );
                            cacheValid = eastl::all_of( cbegin( container ), cend( container ), [treeData, &descriptor]( const VegetationData& entry )
                            {
                                const bool validTransform = std::isfinite( entry._positionAndScale.x ) &&
                                                            std::isfinite( entry._positionAndScale.y ) &&
                                                            std::isfinite( entry._positionAndScale.z ) &&
                                                            std::isfinite( entry._positionAndScale.w ) &&
                                                            std::isfinite( entry._orientationQuat.x ) &&
                                                            std::isfinite( entry._orientationQuat.y ) &&
                                                            std::isfinite( entry._orientationQuat.z ) &&
                                                            std::isfinite( entry._orientationQuat.w ) &&
                                                            entry._positionAndScale.w > 0.f;
                                if ( !validTransform || !treeData )
                                {
                                    return validTransform;
                                }
                                const F32 species = entry._data.x;
                                return std::isfinite( species ) && species >= 0.f &&
                                       species < to_F32( descriptor.treeMeshes.size() ) &&
                                       std::floor( species ) == species &&
                                       descriptor.treeDensities[to_size( species )] > 0.f;
                            } );
                        }
                    }
                }
            }
            if ( !cacheValid )
            {
                Console::warnfn( LOCALE_STR( "WARN_VEGETATION_REGENERATING_INCOMPATIBLE_OR_INVALID_VEGETATION" ), cacheFileName.c_str() );
            }
        }
        if ( !cacheValid )
        {
            container.clear();
            // Trees placed by rules stand on the tree lattice, which leaves the pattern below without points
            const bool ruledTrees = treeData && descriptor.placementRules._enabled;
            if ( ruledTrees )
            {
                container = growTreesByRules();
                DIVIDE_ASSERT( container.size() <= maxInstances, "A chunk grew more trees than its lattices have cells" );
            }
            else
            {
                container.reserve( maxInstances );
            }

            const VegetationPlacementKind kind = treeData ? VegetationPlacementKind::TREES : VegetationPlacementKind::GRASS;
            const U64 placementSeed = VegetationPlacementSeed( descriptor.placementSeed, ID, kind );
            std::array<U32, MAX_VEGETATION_TREE_MESHES> enabledMeshes{};
            std::array<F32, MAX_VEGETATION_TREE_MESHES> treeWeights{};
            size_t enabledCount = 0u;
            const size_t treeMeshCount = treeData ? parent->_treeMeshNames.size() : 0u;
            if ( treeData )
            {
                for ( size_t i = 0u; i < treeMeshCount; ++i )
                {
                    treeWeights[i] = descriptor.treeDensities[i];
                    if ( treeWeights[i] > 0.f )
                    {
                        enabledMeshes[enabledCount++] = to_U32( i );
                    }
                }
                DIVIDE_ASSERT( enabledCount > 0u );
                // The chunk's first trees are one of each enabled mesh, in an order of the chunk's own
                VegetationPlacementRandom chunkRandom( placementSeed );
                for ( size_t i = enabledCount - 1u; i > 0u; --i )
                {
                    std::swap( enabledMeshes[i], enabledMeshes[chunkRandom.below( to_U32( i + 1u ) )] );
                }
            }

            const float2 chunkSize = _chunk->getOffsetAndSize().zw;
            const float2 chunkPos = _chunk->getOffsetAndSize().xy;
            const auto sizeOf = []( const ImageTools::ImageData& image ) noexcept
            {
                const auto dimensions = image.dimensions( 0u, 0u );
                return std::pair<U16, U16>{ dimensions.width, dimensions.height };
            };
            const auto treeMapSize = treeData ? sizeOf( *descriptor.treeMap ) : std::pair<U16, U16>{};
            std::array<std::pair<U16, U16>, MAX_GRASS_MAP_LAYERS> grassMapSizes{};
            for ( size_t i = 0u; !treeData && i < descriptor.grassMaps.size(); ++i )
            {
                grassMapSizes[i] = sizeOf( *descriptor.grassMaps[i]._image );
            }
            const auto& positions = treeData ? parent->_treePositions : parent->_grassPositions;
            const F32 slopeLimit = treeData ? Config::Vegetation::TREE_SLOPE_LIMIT_DEGREES : g_slopeLimitGrass;
            // Each fixed slope rule holds until the terrain's own responses answer in its place
            const bool thinnedByRules = !treeData && descriptor.placementRules.thinsGrass();
            const bool sizedByRules = !treeData && descriptor.placementRules.sizesGrass();
            const bool weighedByRules = !treeData && descriptor.placementRules.weighsGrassSlots();
            const bool ruledGrass = !treeData && descriptor.placementRules.readsGrassSuitability();
            const std::shared_ptr<const GrassSuitability> grassSuitability = ruledGrass ? parent->grassSuitability() : nullptr;

            const Terrain& terrain = _chunk->parent();
            const BoundingBox& terrainBounds = terrain.getBounds();
            const float2 terrainSize{ terrainBounds._max.x - terrainBounds._min.x, terrainBounds._max.z - terrainBounds._min.z };
            const std::span<const PlacementExclusionMap> exclusionMaps{ parent->_placementMaps._exclusions };

            for ( size_t pointIndex = 0u; pointIndex < positions.size(); ++pointIndex )
            {
                float2 pos = positions[pointIndex];
                if ( !ScaleAndCheckBounds( chunkPos, chunkSize, pos ) )
                {
                    continue;
                }
                VegetationPlacementRandom random = VegetationPointRandom( placementSeed, to_U32( pointIndex ) );
                if ( !treeData )
                {
                    pos = GrassPlacementJitter( random, descriptor.grassPlacement, pos, chunkPos, chunkPos + chunkSize );
                }

                const F32 x_fac = std::clamp( (pos.x - terrainBounds._min.x) / (terrainBounds._max.x - terrainBounds._min.x), 0.f, 1.f );
                const F32 y_fac = std::clamp( (pos.y - terrainBounds._min.z) / (terrainBounds._max.z - terrainBounds._min.z), 0.f, 1.f );

                const Terrain::Vert vert = terrain.getVert( x_fac, y_fac, true );

                // Exclusion is absolute: no map, rule or roll below can grow anything here
                if ( descriptor.placementRules.submerges( vert._position.y ) ||
                     PlacementExcluded( exclusionMaps, float2{ x_fac, y_fac }, terrainSize, treeData ) )
                {
                    continue;
                }

                // terrain slope should be taken into account
                const F32 dot = Dot( vert._normal, WORLD_Y_AXIS );
                // Both vectors are normalised, so the dot product is the cosine of the angle
                const Angle::DEGREES_F angle = Angle::to_DEGREES( Angle::RADIANS_F( std::acos( std::clamp( dot, -1.f, 1.f ) ) ) );
                if ( !thinnedByRules && angle > slopeLimit )
                {
                    continue;
                }
                // Rules that only thin the grass let it grow past the limit, where the fixed shrink stays at its smallest
                const F32 slopeScaleFactor = sizedByRules ? 1.f : 1.f - MAP( std::min( angle.value, slopeLimit ), 0.f, slopeLimit, 0.f, 0.9f);

                DIVIDE_ASSERT( vert._position != VECTOR3_ZERO );

                UColour4 colour{ 0u, 0u, 0u, 0u };
                if ( treeData )
                {
                    colour = descriptor.treeMap->getColour( to_I32( x_fac * (treeMapSize.first - 1u) ), to_I32( y_fac * (treeMapSize.second - 1u) ) );
                }
                else
                {
                    std::array<GrassPlacementSample, MAX_GRASS_MAP_LAYERS> samples{};
                    for ( size_t i = 0u; i < descriptor.grassMaps.size(); ++i )
                    {
                        const GrassMapLayer& layer = descriptor.grassMaps[i];
                        samples[i]._colour = layer._image->getColour( to_I32( x_fac * (grassMapSizes[i].first - 1u) ),
                                                                      to_I32( y_fac * (grassMapSizes[i].second - 1u) ) );
                        samples[i]._channelMask = layer._channelMask;
                    }
                    colour = GrassPlacementColour( { samples.data(), descriptor.grassMaps.size() } );
                }
                const U8 index = BestIndex( colour );
                const F32 colourVal = colour[index];
                if ( colourVal <= EPSILON_F32 )
                {
                    continue;
                }

                F32 ruleScale = 1.f;
                bool growsBlades = true;
                GrassSlotWeights slotWeights{};
                if ( ruledGrass )
                {
                    const GrassRuleResult rule = ApplyGrassRules( descriptor.placementRules._grass, *grassSuitability, placementSeed, to_U32( pointIndex ), float2{ x_fac, y_fac } );
                    if ( !rule._grows )
                    {
                        continue;
                    }
                    ruleScale = rule._sizeScale;
                    growsBlades = rule._growsBlades;
                    if ( weighedByRules )
                    {
                        slotWeights = SampleGrassSlotWeights( *grassSuitability, float2{ x_fac, y_fac } );
                    }
                }

                U32 meshID = 0u;
                U8 arrayLayer = 0u;
                F32 scale = 1.f;
                F32 leanShare = 1.f;
                if ( treeData )
                {
                    meshID = container.size() < enabledCount
                                 ? enabledMeshes[container.size()]
                                 : to_U32( random.pick( { treeWeights.data(), treeMeshCount } ) );
                    const F32 xmlScale = descriptor.treeScales[meshID];
                    scale = CLAMPED( (colourVal + 1.f) / 256.f * xmlScale,
                                     xmlScale * Config::Vegetation::GRASS_MIN_DENSITY_SCALE,
                                     xmlScale * Config::Vegetation::GRASS_MAX_DENSITY_SCALE );
                }
                else
                {
                    const GrassClump clump = ChooseGrassClump( random, descriptor, pos, index, colour[index], slotWeights );
                    if ( !growsBlades && !clump._isClutter )
                    {
                        continue;
                    }
                    arrayLayer = clump._layer;
                    scale      = clump._scale * slopeScaleFactor * ruleScale;
                    leanShare  = clump._leanShare;
                }

                DIVIDE_ASSERT( scale > EPSILON_F32 );

                VegetationData entry = {};
                entry._positionAndScale.set( vert._position, scale );
                const Angle::RADIANS_F spin = Angle::to_RADIANS( Angle::DEGREES_F( random.unit() * 360.f ) );
                if ( treeData )
                {
                    quatf modelRotation;
                    modelRotation.fromEuler( Angle::to_RADIANS( vec3<Angle::DEGREES_F>( descriptor.treeRotations[meshID] ) ) );
                    entry._orientationQuat = VegetationTreeOrientation( modelRotation, spin )._elements;
                }
                else
                {
                    // Grass follows the ground: stand it on the terrain normal, leant a little its own way, then spin it about that axis.
                    const float3 up = GrassClumpUp( random, descriptor.grassPlacement, leanShare, vert._normal );
                    const quatf groundRotation = RotationFromVToU( WORLD_Y_AXIS, up, WORLD_Z_NEG_AXIS );
                    entry._orientationQuat = (quatf( up, spin ) * groundRotation)._elements;
                }
                entry._data = {
                    treeData ? to_F32( meshID ) : to_F32( arrayLayer ),
                    treeData ? 0.f : to_F32( ID ),
                    1.0f,
                    1.0f
                };

                container.push_back( entry );
            }

            if ( cacheUsable )
            {
                chunkCache.clear();
                chunkCache << cacheVersion;
                chunkCache << sourceHash;
                chunkCache << container.size();
                if ( !container.empty() )
                {
                    chunkCache.append( container.data(), container.size() );
                }
                if ( !chunkCache.dumpToFile( Paths::g_terrainCacheLocation, cacheFileName ) )
                {
                    Console::errorfn( LOCALE_STR( "ERROR_VEGETATION_CACHE_WRITE" ), cacheFileName );
                }
            }
        }

        Console::printfn( LOCALE_STR( "CREATE_GRASS_END" ) );

        return container;
    }

}
