// Copyright (c) 2026 DIVIDE-Studio
// Throwaway import experiment. One static asset per fixture, with its node hierarchy flattened.
namespace Divide::GIPrototype
{
    void ImportField( Import::ImportData& mesh )
    {
        if ( !Tier() )
        {
            return;
        }
        const auto& scene = RenderSmokeTest::Scene();
        const bool city = scene == "GICity";
        const bool grey = scene == "GIGreybox";
        const std::string_view name = mesh.modelName().c_str();
        if ( !name.ends_with( city ? "VirtualCity.glb" : grey ? "GIGreybox.glb" : "Sponza.gltf" ) )
        {
            return;
        }
        Time::ProfileTimer timer;
        timer.start();
        World& world = Data();
        const U32 n = std::clamp( Setting( "DVD_GI_SIZE", 64u * ( Tier() + 1u ) ), 64u, 256u );
        const U32 h = n / 2u;
        const U32 volume = n * h * n;
        const F32 extent = grey ? 32.f : city ? 208.f : 4000.f;
        world.dimension = n;
        world.cellSize = extent / to_F32( n );
        auto& field = world.cells;
        field.reserve( volume + (scene == "WarScene" ? 65536u : 0u) );
        field.resize( volume, 127u );
        const U32 version = Setting( "DVD_GI_VERSION", 2u );
        U64 source = mesh._sourceHash;
        for ( const auto& part : mesh._subMeshData )
        {
            const auto& tex = part._material._textures[to_base(TextureSlot::UNIT0)];
            U64 digest = 0;
            if ( !tex.textureName().empty() && SourceIndex::ContentHash( tex.texturePath() / tex.textureName().c_str(), digest ) )
            {
                source = (source ^ digest) * prime_64_const;
            }
        }
        constexpr U8 footer = 93u;
        const auto path = Util::StringFormat( "{}.prototype-sdf", Import::FlatGeometryCacheFileName( mesh ) );
        const size_t bytes = volume * sizeof( U32 );
        ByteBuffer cache;
        bool hit = false;
        if ( mesh._sourceHash && cache.loadFromFile( Paths::g_geometryCacheLocation, path, footer ) && cache.bufferSize() >= 16u )
        {
            U64 hash = 0;
            U32 storedVersion = 0, size = 0;
            cache >> hash >> storedVersion >> size;
            hit = hash == source && size == n && storedVersion == version && cache.bufferSize() == bytes + 1u;
            if ( hit )
            {
                cache.read( reinterpret_cast<Byte*>( field.data() ), bytes );
            }
            else
            {
                Console::printfn( "[GI] invalidate source={} settings={} version={}", hash != source, size != n, storedVersion != version );
            }
        }
        if ( !hit )
        {
            cache.clear();
            const auto visit = [&]( const auto& self, const MeshNodeData& node, const mat4<F32>& parent ) -> void
            {
                for ( const U32 id : node._meshIndices )
                {
                    const auto& sub = mesh._subMeshData[id];
                    if ( sub._material.alphaMode() == Import::AlphaMode::BLENDED || sub._boneCount )
                    {
                        continue;
                    }
                    auto c = sub._material.baseColour();
                    const auto& tex = sub._material._textures[to_base(TextureSlot::UNIT0)];
                    FColour3 average;
                    if ( !tex.textureName().empty() && ImageTools::AverageColour( tex.texturePath(), tex.textureName().c_str(), average ) )
                    {
                        c.r *= average.r * average.r;
                        c.g *= average.g * average.g;
                        c.b *= average.b * average.b;
                    }
                    auto pack = []( F32 v ) { return to_U32( std::clamp( v, 0.f, 1.f ) * 255.f ); };
                    const U32 colour = (pack(c.r) << 8u) | (pack(c.g) << 16u) | (pack(c.b) << 24u);
                    auto pos = [&]( U32 i )
                    {
                        float3 p = parent.transformCoord( mesh._vertexBuffer->getPosition( i ) );
                        if ( city )
                        {
                            p = float3{ p.x, p.z, -p.y } * 0.0254f;
                        }
                        return p / world.cellSize + float3{ 0.5f, 0.05f, 0.5f } * to_F32( n );
                    };
                    for ( const uint3& tri : sub._triangles[0] )
                    {
                        const float3 a = pos( tri.x ), b = pos( tri.y ), c0 = pos( tri.z );
                        const float3 u = b - a, v = c0 - a;
                        const U32 steps = 1u + to_U32( 1.6f * std::max( u.length(), v.length() ) );
                        for ( U32 j = 0; j <= steps; ++j )
                        {
                            const float3 start = a + v * (to_F32(j) / steps);
                            for ( U32 k = 0; k <= steps - j; ++k )
                            {
                                const float3 p = start + u * (to_F32(k) / steps);
                                if ( p.x >= 0 && p.x < n && p.y >= 0 && p.y < h && p.z >= 0 && p.z < n )
                                {
                                    field[to_U32(p.x) + n * (to_U32(p.y) + h * to_U32(p.z))] = colour;
                                }
                            }
                        }
                    }
                }
                for ( const auto& child : node._children )
                {
                    self( self, child, parent * child._transform );
                }
            };
            visit( visit, mesh._nodeData, MAT4_IDENTITY );

            // Six-connected outside flood, followed by a separable Manhattan distance transform.
            // The tracer scales positive distances by 1/sqrt(3) before stepping.
            vector<U32> queue;
            queue.reserve( volume );
            auto mark = [&]( U32 i )
            {
                if ( field[i] == 127u )
                {
                    field[i] = 255u;
                    queue.push_back( i );
                }
            };
            const U32 plane = n * h;
            for ( U32 i = 0; i < volume; ++i )
            {
                if ( i % n == 0 || i % n == n-1 || i % plane < n || i % plane >= plane-n || i < plane || i >= volume-plane )
                {
                    mark( i );
                }
            }
            for ( size_t j = 0; j < queue.size(); ++j )
            {
                const U32 i = queue[j];
                if ( i % n > 0 ) mark( i-1 );
                if ( i % n < n-1 ) mark( i+1 );
                if ( i % plane >= n ) mark( i-n );
                if ( i % plane < plane-n ) mark( i+n );
                if ( i >= plane ) mark( i-plane );
                if ( i < volume-plane ) mark( i+plane );
            }
            for ( const U32 stride : { 1u, n, plane } )
            {
                const U32 len = stride == n ? h : n;
                for ( U32 base = 0; base < volume; base += stride * len )
                {
                    auto relax = [&]( U32 dst, U32 src )
                    {
                        const U32 d = (field[src] & 127u) + 1u;
                        if ( d < (field[dst] & 127u) )
                        {
                            field[dst] = (field[dst] & 128u) | d | (field[src] & 0xffffff00u);
                        }
                    };
                    for ( U32 j = stride; j < stride * len; ++j ) relax( base+j, base+j-stride );
                    for ( U32 j = stride * len; j-- > stride; ) relax( base+j-stride, base+j );
                }
            }
            cache << source << version << n;
            cache.append( reinterpret_cast<const Byte*>( field.data() ), bytes );
            cache << footer;
            if ( !cache.dumpToFile( Paths::g_geometryCacheLocation, path, footer ) )
            {
                Console::errorfn( "[GI] field cache write failed" );
            }
        }
        timer.stop();
        Console::printfn( "[GI] mesh={} cache={} hash={} size={} version={} bytes={} scratch={} ms={}", name, hit ? "hit" : "build", mesh._sourceHash, n, version, bytes, hit ? bytes : bytes*2, Time::MicrosecondsToMilliseconds<F32>(timer.get()) );
        world.ready.store( true );
    }
}
