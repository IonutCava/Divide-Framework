// Copyright (c) 2026 DIVIDE-Studio

#include "Headers/VolumeGeometry.h"

#include "Core/Resources/Headers/ResourceCache.h"
#include "ECS/Components/Headers/BoundsComponent.h"
#include "ECS/Components/Headers/RenderingComponent.h"
#include "ECS/Components/Headers/TransformComponent.h"
#include "Environment/Terrain/Headers/Terrain.h"
#include "Geometry/Material/Headers/Material.h"
#include "Geometry/Shapes/Headers/Object3D.h"
#include "Graphs/Headers/SceneGraph.h"
#include "Graphs/Headers/SceneGraphNode.h"
#include "Platform/Video/Buffers/VertexBuffer/Headers/VertexBuffer.h"
#include "Platform/Video/Textures/Headers/Texture.h"
#include "Utility/Headers/ImageTools.h"

#include <meshoptimizer.h>
#include <numeric>

namespace Divide
{
    using namespace Config::LightingVolumes;

    namespace
    {
        constexpr U32 WORDS_PER_SURFACE = 4u;
        /// The emitters carry the surface's light, so probes that see it must not add it again
        constexpr U32 EMITTER_FLAG = 1u << 31u;
        /// Below one, so that the light in a closed white room settles
        constexpr F32 MAX_ALBEDO = 0.95f;
        constexpr F32 TERRAIN_TILE_SIZE = 8.f;
        const FColour3 TERRAIN_ALBEDO{ 0.22f, 0.26f, 0.12f };

        constexpr SceneNodeType SURFACE_TYPES[]
        {
            SceneNodeType::TYPE_SUBMESH,
            SceneNodeType::TYPE_BOX_3D,
            SceneNodeType::TYPE_SPHERE_3D,
            SceneNodeType::TYPE_QUAD_3D,
            SceneNodeType::TYPE_TERRAIN
        };

        /// Part of a glowing surface, small enough to light a probe like a point. The few directions a probe looks in would
        /// miss a thin tube or overstate it.
        struct Emitter
        {
            float3 _centre;
            /// The area seen from direction d is about _quarterArea + dot( _halfFacing, d )
            float3 _halfFacing;
            F32 _radius{ 0.f };
            F32 _quarterArea{ 0.f };
            U32 _surface{ 0u };
        };

        struct SurfaceProxy
        {
            vector<float3> _corners; ///< Three per triangle, in world space
            F32 _share{ 0.f };
            size_t _target{ 0u };
        };

        [[nodiscard]] bool IsUnderSky( const SceneGraphNode& node )
        {
            for ( const SceneGraphNode* parent = node.parent(); parent != nullptr; parent = parent->parent() )
            {
                if ( parent->getNode().type() == SceneNodeType::TYPE_SKY )
                {
                    return true;
                }
            }
            return false;
        }

        [[nodiscard]] Material* SurfaceMaterial( const SceneGraphNode& node )
        {
            const Handle<Material> material = node.get<RenderingComponent>()->getMaterialInstance();
            return material == INVALID_HANDLE<Material> ? nullptr : Get( material );
        }

        [[nodiscard]] bool IsStaticSurface( const SceneGraphNode& node )
        {
            if ( node.usageContext() != NodeUsageContext::NODE_STATIC ||
                 !node.hasFlag( SceneGraphNode::Flags::ACTIVE ) ||
                 node.hasFlag( SceneGraphNode::Flags::VEGETATION_TREE ) ||
                 node.HasComponents( ComponentType::ANIMATION ) ||
                 !node.HasComponents( ComponentType::RENDERING ) ||
                 !node.HasComponents( ComponentType::BOUNDS ) )
            {
                return false;
            }
            return node.get<RenderingComponent>()->renderOptionEnabled( RenderingComponent::RenderOptions::IS_VISIBLE ) && !IsUnderSky( node );
        }

        template<typename Visitor>
        void VisitSurfaces( const SceneGraph& graph, const OBB& box, bool& loadingOut, Visitor&& visitor )
        {
            BoundingBox reach = box.toBoundingBox();
            reach._min -= float3{ PROBE_REACH };
            reach._max += float3{ PROBE_REACH };

            for ( const SceneNodeType type : SURFACE_TYPES )
            {
                for ( SceneGraphNode* node : graph.getNodesByType( type ) )
                {
                    if ( node->hasFlag( SceneGraphNode::Flags::LOADING ) )
                    {
                        loadingOut = loadingOut || node->usageContext() == NodeUsageContext::NODE_STATIC;
                        continue;
                    }
                    if ( !IsStaticSurface( *node ) || !node->get<BoundsComponent>()->getBoundingBox().collision( reach ) )
                    {
                        continue;
                    }
                    const Material* material = SurfaceMaterial( *node );
                    if ( type != SceneNodeType::TYPE_TERRAIN && ( material == nullptr || ( material->hasTransparency() && !material->isAlphaTested() ) ) )
                    {
                        continue;
                    }
                    visitor( *node, material );
                }
            }
        }

        template<typename T>
        void HashBytes( U64& hash, const T& value ) noexcept
        {
            for ( const Byte byte : std::bit_cast<std::array<Byte, sizeof( T )>>( value ) )
            {
                hash = ( hash ^ to_U64( byte ) ) * prime_64_const;
            }
        }

        [[nodiscard]] U64 HashSurface( const SceneGraphNode& node, const Material* material )
        {
            U64 hash = val_64_const;
            HashBytes( hash, node.getGUID() );
            const mat4<F32>& transform = node.get<TransformComponent>()->getWorldMatrix();
            for ( U8 i = 0u; i < 16u; ++i )
            {
                HashBytes( hash, transform.mat[i] );
            }
            if ( material != nullptr )
            {
                const FColour4 albedo = material->properties().baseColour();
                const FColour3 emission = material->properties().emissive();
                for ( const F32 value : { albedo.r, albedo.g, albedo.b, emission.r, emission.g, emission.b } )
                {
                    HashBytes( hash, value );
                }
                for ( const TextureSlot slot : { TextureSlot::UNIT0, TextureSlot::EMISSIVE } )
                {
                    const Handle<Texture> texture = material->getTexture( slot );
                    HashBytes( hash, texture == INVALID_HANDLE<Texture> ? U32_MAX : texture._index );
                }
            }
            return hash;
        }

        void CopyTerrain( Terrain& terrain, const OBB& box, VolumeGeometrySource& source )
        {
            const BoundingBox region = box.toBoundingBox();
            const BoundingBox bounds = terrain.getBounds();
            const auto range = []( const F32 min, const F32 max, const F32 boundsMin, const F32 boundsMax )
            {
                const I32 first = to_I32( std::floor( std::max( min - PROBE_REACH, boundsMin ) / TERRAIN_TILE_SIZE ) );
                const I32 last  = to_I32( std::ceil( std::min( max + PROBE_REACH, boundsMax ) / TERRAIN_TILE_SIZE ) );
                return std::pair{ first, last - first };
            };
            const auto [firstX, tilesX] = range( region._min.x, region._max.x, bounds._min.x, bounds._max.x );
            const auto [firstZ, tilesZ] = range( region._min.z, region._max.z, bounds._min.z, bounds._max.z );
            if ( tilesX <= 0 || tilesZ <= 0 )
            {
                return;
            }

            VolumeGeometrySource::Surface surface{};
            surface._transform = MAT4_IDENTITY;
            surface._albedo = TERRAIN_ALBEDO;
            surface._mesh = to_U32( source._meshes.size() );
            vector<float3>& positions = source._meshes.emplace_back();
            positions.reserve( to_size( tilesX + 1 ) * to_size( tilesZ + 1 ) );
            surface._triangles.reserve( 2u * to_size( tilesX ) * to_size( tilesZ ) );
            const U32 row = to_U32( tilesX + 1 );
            for ( I32 z = 0; z <= tilesZ; ++z )
            {
                for ( I32 x = 0; x <= tilesX; ++x )
                {
                    const F32 worldX = CLAMPED( to_F32( firstX + x ) * TERRAIN_TILE_SIZE, bounds._min.x, bounds._max.x );
                    const F32 worldZ = CLAMPED( to_F32( firstZ + z ) * TERRAIN_TILE_SIZE, bounds._min.z, bounds._max.z );
                    positions.emplace_back( worldX, terrain.getVertFromGlobal( worldX, worldZ, false )._position.y, worldZ );
                    if ( x < tilesX && z < tilesZ )
                    {
                        const U32 corner = to_U32( z ) * row + to_U32( x );
                        surface._triangles.emplace_back( corner, corner + row, corner + 1u );
                        surface._triangles.emplace_back( corner + 1u, corner + row, corner + row + 1u );
                    }
                }
            }
            source._surfaces.push_back( MOV( surface ) );
        }

        /// The average colour of an image, in linear space
        [[nodiscard]] FColour3 AverageTexture( const ResourcePath& path, const std::string_view name )
        {
            static Mutex s_lock;
            static hashMap<U64, FColour3> s_averages;

            if ( name.empty() )
            {
                return FColour3{ 1.f, 1.f, 1.f };
            }
            const U64 key = _ID( ( path / name ).string() );
            {
                LockGuard<Mutex> lock( s_lock );
                if ( const auto it = s_averages.find( key ); it != s_averages.cend() )
                {
                    return it->second;
                }
            }
            FColour3 average{ 1.f, 1.f, 1.f };
            if ( ImageTools::AverageColour( path, name, average ) )
            {
                average.set( average.r * average.r, average.g * average.g, average.b * average.b );
            }
            else
            {
                average.set( 1.f, 1.f, 1.f );
            }
            LockGuard<Mutex> lock( s_lock );
            s_averages.emplace( key, average );
            return average;
        }

        /// Splits a glowing surface into pieces of about a metre. Returns false for a broad surface, which probes see well.
        [[nodiscard]] bool AppendEmitters( const vector<float3>& corners, const U32 surface, vector<Emitter>& emitters )
        {
            constexpr size_t MAX_PIECES = 16u;
            constexpr F32 JOIN_DISTANCE = 0.6f;
            constexpr F32 MAX_RADIUS = 1.5f;

            struct Piece
            {
                float3 _weighted;
                float3 _facing;
                float3 _min;
                float3 _max;
                F32 _area{ 0.f };
                std::array<I32, 3> _cell{};
            };
            fixed_vector<Piece, MAX_PIECES> pieces;
            for ( size_t i = 0u; i + 2u < corners.size(); i += 3u )
            {
                const float3 centre = ( corners[i] + corners[i + 1u] + corners[i + 2u] ) / 3.f;
                const float3 facing = Cross( corners[i + 1u] - corners[i], corners[i + 2u] - corners[i] ) * 0.5f;
                const F32 area = facing.length();
                if ( area <= 0.f )
                {
                    continue;
                }
                const std::array<I32, 3> cell{ to_I32( std::floor( centre.x ) ), to_I32( std::floor( centre.y ) ), to_I32( std::floor( centre.z ) ) };
                auto it = std::find_if( pieces.begin(), pieces.end(), [&cell]( const Piece& piece ) { return piece._cell == cell; } );
                if ( it == pieces.end() )
                {
                    if ( pieces.size() == MAX_PIECES )
                    {
                        return false;
                    }
                    pieces.push_back( Piece{ ._weighted = {}, ._facing = {}, ._min = centre, ._max = centre, ._area = 0.f, ._cell = cell } );
                    it = pieces.end() - 1;
                }
                it->_weighted = it->_weighted + centre * area;
                it->_facing = it->_facing + facing;
                it->_area += area;
                for ( const size_t corner : { i, i + 1u, i + 2u } )
                {
                    it->_min = Min( it->_min, corners[corner] );
                    it->_max = Max( it->_max, corners[corner] );
                }
            }
            // A grid line can cut one tube in two. Join pieces that nearly share a centre.
            for ( size_t i = 0u; i < pieces.size(); ++i )
            {
                for ( size_t j = i + 1u; j < pieces.size(); )
                {
                    Piece& a = pieces[i];
                    const Piece& b = pieces[j];
                    if ( ( a._weighted / a._area - b._weighted / b._area ).length() > JOIN_DISTANCE )
                    {
                        ++j;
                        continue;
                    }
                    a._weighted = a._weighted + b._weighted;
                    a._facing = a._facing + b._facing;
                    a._area += b._area;
                    a._min = Min( a._min, b._min );
                    a._max = Max( a._max, b._max );
                    pieces.erase( pieces.begin() + j );
                }
            }
            if ( std::any_of( pieces.begin(), pieces.end(), []( const Piece& piece ) { return ( piece._max - piece._min ).length() * 0.5f > MAX_RADIUS; } ) )
            {
                return false;
            }
            for ( const Piece& piece : pieces )
            {
                emitters.push_back( Emitter{ ._centre = piece._weighted / piece._area,
                                             ._halfFacing = piece._facing * 0.5f,
                                             ._radius = ( piece._max - piece._min ).length() * 0.5f,
                                             ._quarterArea = piece._area * 0.25f,
                                             ._surface = surface } );
            }
            return true;
        }

        /// The faintest surfaces lose their emitters beyond the limit. Probes then see their glow in the captures instead.
        void LimitEmitters( vector<Emitter>& emitters, const vector<F32>& surfacePower )
        {
            if ( emitters.size() <= MAX_EMITTERS_PER_VOLUME )
            {
                return;
            }
            std::ranges::stable_sort( emitters, [&surfacePower]( const Emitter& a, const Emitter& b )
            {
                return surfacePower[a._surface - 1u] > surfacePower[b._surface - 1u];
            } );
            // A surface keeps all of its emitters or none
            size_t kept = MAX_EMITTERS_PER_VOLUME;
            while ( kept > 0u && emitters[kept]._surface == emitters[kept - 1u]._surface )
            {
                --kept;
            }
            emitters.erase( emitters.begin() + kept, emitters.end() );
        }

        /// The triangles of a surface that probes can reach, and how many of the volume's triangles the surface deserves
        [[nodiscard]] SurfaceProxy PlaceSurface( const VolumeGeometrySource& source, const VolumeGeometrySource::Surface& surface )
        {
            // Square metres. One huge ground plane must not starve the rest.
            constexpr F32 MAX_TRIANGLE_AREA = 50.f;
            // Metres outside the box at which a surface gets half the detail
            constexpr F32 DETAIL_FALLOFF = 8.f;

            SurfaceProxy proxy{};
            proxy._corners.reserve( surface._triangles.size() * 3u );
            const vector<float3>& positions = source._meshes[surface._mesh];
            const float3 half = source._box.halfExtents();
            const auto& axis = source._box.axis();
            F32 area = 0.f;
            F32 nearest = PROBE_REACH;
            for ( const uint3& triangle : surface._triangles )
            {
                std::array<float3, 3> corners{};
                float3 min{ F32_MAX };
                float3 max{ -F32_MAX };
                for ( U8 i = 0u; i < 3u; ++i )
                {
                    corners[i] = surface._transform.transformCoord( positions[triangle[i]] );
                    const float3 offset = corners[i] - source._box.position();
                    const float3 local{ Dot( offset, axis[0] ), Dot( offset, axis[1] ), Dot( offset, axis[2] ) };
                    min = Min( min, local );
                    max = Max( max, local );
                }
                const F32 distance = std::max( { min.x - half.x, min.y - half.y, min.z - half.z, -max.x - half.x, -max.y - half.y, -max.z - half.z, 0.f } );
                const F32 triangleArea = Cross( corners[1] - corners[0], corners[2] - corners[0] ).length() * 0.5f;
                if ( distance > PROBE_REACH || !( triangleArea > 0.f ) )
                {
                    continue;
                }
                nearest = std::min( nearest, distance );
                area += std::min( triangleArea, MAX_TRIANGLE_AREA );
                proxy._corners.insert( proxy._corners.end(), corners.data(), corners.data() + corners.size() );
            }
            // The square root lets small surfaces survive
            proxy._share = std::sqrt( area ) / ( 1.f + nearest / DETAIL_FALLOFF );
            return proxy;
        }

        /// Each surface is simplified on its own. One pass over everything merges thin coloured cloth into the wall behind it.
        void SimplifySurface( SurfaceProxy& proxy )
        {
            const size_t count = proxy._corners.size();
            const size_t target = proxy._target * 3u;
            if ( count <= target )
            {
                return;
            }
            const F32* positions = &proxy._corners[0].x;
            constexpr size_t stride = sizeof( float3 );
            vector<U32> indices( count ), welded( count ), result( count );
            std::iota( indices.begin(), indices.end(), 0u );
            // Edge collapses need shared corners. The sparse mode ignores the copies left over, which would lock every edge.
            meshopt_generateShadowIndexBuffer( welded.data(), indices.data(), count, positions, count, stride, stride );
            result.resize( meshopt_simplify( result.data(), welded.data(), count, positions, count, stride, target, 1.f, meshopt_SimplifyPrune | meshopt_SimplifySparse ) );
            if ( result.size() < target / 2u )
            {
                // Pruning drops whole pieces, even the only one.
                result.resize( count );
                result.resize( meshopt_simplify( result.data(), welded.data(), count, positions, count, stride, target, 1.f, meshopt_SimplifySparse ) );
            }
            // Loose cloth and leaves can stop far above the target.
            if ( result.size() > target + target / 2u )
            {
                welded.swap( result );
                result.resize( welded.size() );
                result.resize( meshopt_simplifySloppy( result.data(), welded.data(), welded.size(), positions, count, stride, nullptr, target, 1.f ) );
            }
            vector<float3> corners( result.size() );
            std::ranges::transform( result, corners.begin(), [&proxy]( const U32 index ) { return proxy._corners[index]; } );
            proxy._corners.swap( corners );
        }

        /// Shares the triangles out. What small surfaces do not need goes to the others.
        void AssignTargets( vector<SurfaceProxy>& proxies )
        {
            const size_t minimum = CLAMPED( TRIANGLES_PER_VOLUME / ( 2u * std::max<size_t>( proxies.size(), 1u ) ), size_t{ 4u }, size_t{ 24u } );
            size_t budget = TRIANGLES_PER_VOLUME;
            F32 shares = 0.f;
            for ( const SurfaceProxy& proxy : proxies )
            {
                shares += proxy._share;
            }
            bool changed = true;
            while ( changed )
            {
                changed = false;
                const F32 perShare = to_F32( budget ) / std::max( shares, 1e-6f );
                for ( SurfaceProxy& proxy : proxies )
                {
                    const size_t count = proxy._corners.size() / 3u;
                    if ( proxy._target == 0u && count > 0u && to_F32( count ) <= perShare * proxy._share )
                    {
                        proxy._target = count;
                        budget -= std::min( budget, count );
                        shares -= proxy._share;
                        changed = true;
                    }
                }
            }
            for ( SurfaceProxy& proxy : proxies )
            {
                if ( proxy._target == 0u )
                {
                    proxy._target = std::max( minimum, to_size( to_F32( budget ) * proxy._share / std::max( shares, 1e-6f ) ) );
                }
            }
        }
    }

    VolumeGeometryState InspectVolumeGeometry( const SceneGraph& graph, const OBB& box )
    {
        PROFILE_SCOPE_AUTO( Profiler::Category::Scene );

        VolumeGeometryState state{};
        VisitSurfaces( graph, box, state._loading, [&state]( const SceneGraphNode& node, const Material* material )
        {
            state._fingerprint += HashSurface( node, material );
        } );
        return state;
    }

    VolumeGeometrySource CopyVolumeGeometry( const SceneGraph& graph, const OBB& box )
    {
        PROFILE_SCOPE_AUTO( Profiler::Category::Scene );

        VolumeGeometrySource source{};
        source._box = box;
        hashMap<const VertexBuffer*, U32> meshes;
        bool loading = false;
        VisitSurfaces( graph, box, loading, [&]( SceneGraphNode& node, const Material* material )
        {
            if ( node.getNode().type() == SceneNodeType::TYPE_TERRAIN )
            {
                CopyTerrain( node.getNode<Terrain>(), box, source );
                return;
            }
            Object3D& object = node.getNode<Object3D>();
            if ( !object.hasGeometryBuffer() )
            {
                return;
            }
            const VertexBuffer* buffer = object.geometryBuffer();
            const auto [mesh, added] = meshes.try_emplace( buffer, to_U32( source._meshes.size() ) );
            if ( added )
            {
                vector<float3>& positions = source._meshes.emplace_back();
                positions.reserve( buffer->getVertices().size() );
                for ( const VertexBuffer::Vertex& vertex : buffer->getVertices() )
                {
                    positions.push_back( vertex._position );
                }
            }

            VolumeGeometrySource::Surface& surface = source._surfaces.emplace_back();
            surface._transform = node.get<TransformComponent>()->getWorldMatrix();
            surface._triangles = object.getTriangles( object.getGeometryPartitionID( 0u ) );
            surface._mesh = mesh->second;
            const FColour4 albedo = material->properties().baseColour();
            surface._albedo.set( albedo.r, albedo.g, albedo.b );
            surface._emission = material->properties().emissive();
            if ( const Handle<Texture> texture = material->getTexture( TextureSlot::UNIT0 ); texture != INVALID_HANDLE<Texture> )
            {
                surface._albedoPath = Get( texture )->assetLocation();
                surface._albedoName = Get( texture )->assetName();
            }
            if ( const Handle<Texture> texture = material->getTexture( TextureSlot::EMISSIVE ); texture != INVALID_HANDLE<Texture> )
            {
                surface._emissionPath = Get( texture )->assetLocation();
                surface._emissionName = Get( texture )->assetName();
            }
        } );
        return source;
    }

    VolumeGeometry SimplifyVolumeGeometry( const VolumeGeometrySource& source, const std::atomic_bool& cancelled )
    {
        PROFILE_SCOPE_AUTO( Profiler::Category::Streaming );

        VolumeGeometry geometry{};
        // Captures store the surface in 16 bits
        const size_t surfaceCount = std::min( source._surfaces.size(), to_size( U16_MAX ) );
        geometry._surfaceCount = to_U32( surfaceCount );
        vector<U32>& words = geometry._words;
        words.push_back( 0u );

        vector<SurfaceProxy> proxies( surfaceCount );
        vector<Emitter> emitters;
        vector<F32> emittedPower( surfaceCount, 0.f );
        for ( size_t i = 0u; i < surfaceCount; ++i )
        {
            if ( cancelled.load( std::memory_order_relaxed ) )
            {
                return geometry;
            }
            const VolumeGeometrySource::Surface& surface = source._surfaces[i];
            proxies[i] = PlaceSurface( source, surface );
            geometry._sourceTriangleCount += to_U32( proxies[i]._corners.size() / 3u );

            FColour3 albedo = surface._albedo;
            FColour3 emission = surface._emission;
            if ( !proxies[i]._corners.empty() )
            {
                albedo *= AverageTexture( surface._albedoPath, surface._albedoName.c_str() );
                if ( emission.r + emission.g + emission.b > 0.f )
                {
                    emission *= AverageTexture( surface._emissionPath, surface._emissionName.c_str() );
                }
            }
            const auto pack = []( const F32 value ) { return to_U32( CLAMPED( value, 0.f, MAX_ALBEDO ) * 255.f + 0.5f ); };
            // Surfaces count from one
            const size_t first = emitters.size();
            if ( emission.r + emission.g + emission.b > 0.f && AppendEmitters( proxies[i]._corners, to_U32( i + 1u ), emitters ) )
            {
                for ( size_t e = first; e < emitters.size(); ++e )
                {
                    emittedPower[i] += emitters[e]._quarterArea * std::max( { emission.r, emission.g, emission.b } );
                }
            }
            words.push_back( pack( albedo.r ) | pack( albedo.g ) << 8u | pack( albedo.b ) << 16u );
            for ( const F32 value : { emission.r, emission.g, emission.b } )
            {
                words.push_back( std::bit_cast<U32>( value ) );
            }
        }
        DIVIDE_ASSERT( words.size() == 1u + WORDS_PER_SURFACE * surfaceCount );

        LimitEmitters( emitters, emittedPower );
        for ( const Emitter& emitter : emitters )
        {
            words[1u + WORDS_PER_SURFACE * ( emitter._surface - 1u )] |= EMITTER_FLAG;
            for ( const F32 value : { emitter._centre.x, emitter._centre.y, emitter._centre.z, emitter._radius,
                                      emitter._halfFacing.x, emitter._halfFacing.y, emitter._halfFacing.z, emitter._quarterArea } )
            {
                words.push_back( std::bit_cast<U32>( value ) );
            }
            words.push_back( emitter._surface );
        }
        geometry._emitterCount = to_U32( emitters.size() );
        words.push_back( geometry._emitterCount );
        words[0] = to_U32( words.size() );

        AssignTargets( proxies );
        for ( size_t i = 0u; i < surfaceCount; ++i )
        {
            if ( cancelled.load( std::memory_order_relaxed ) )
            {
                return geometry;
            }
            SimplifySurface( proxies[i] );
        }

        // Simplification can miss its target. Leave out the least important surfaces if that adds up to too much.
        vector<U32> order( surfaceCount );
        std::iota( order.begin(), order.end(), 0u );
        std::ranges::stable_sort( order, [&proxies]( const U32 a, const U32 b ) { return proxies[a]._share > proxies[b]._share; } );
        vector<bool> kept( surfaceCount, false );
        for ( const U32 i : order )
        {
            const U32 count = to_U32( proxies[i]._corners.size() / 3u );
            if ( geometry._triangleCount + count <= MAX_TRIANGLES_PER_VOLUME )
            {
                geometry._triangleCount += count;
                kept[i] = true;
            }
        }
        words.reserve( words.size() + to_size( geometry._triangleCount ) * 10u );
        for ( size_t i = 0u; i < surfaceCount; ++i )
        {
            const vector<float3>& corners = proxies[i]._corners;
            for ( size_t c = 0u; kept[i] && c < corners.size(); ++c )
            {
                words.push_back( std::bit_cast<U32>( corners[c].x ) );
                words.push_back( std::bit_cast<U32>( corners[c].y ) );
                words.push_back( std::bit_cast<U32>( corners[c].z ) );
                if ( c % 3u == 2u )
                {
                    words.push_back( to_U32( i + 1u ) );
                }
            }
        }
        return geometry;
    }
} // namespace Divide
