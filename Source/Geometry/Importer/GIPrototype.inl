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
        const U32 n = std::clamp( Setting( "DVD_GI_SIZE", 64u * ( Tier() + 1u ) ), 64u, 256u ) & ~15u;
        const U32 h = n / 2u;
        const U32 volume = n * h * n;
        const F32 extent = grey ? 32.f : city ? 208.f : 4000.f;
        world.dimension = n;
        world.cellSize = extent / to_F32( n );
        auto& field = world.cells;
        // Three coarser levels. Each parent has an eight-bit child occupancy mask.
        const U32 words = volume + (volume >> 3u) + (volume >> 6u) + (volume >> 9u);
        field.reserve( words + (scene == "WarScene" ? 65536u : 0u) );
        field.resize( words, 0u );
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
                                field[to_U32(p.x) + n * (to_U32(p.y) + h * to_U32(p.z))] = colour | 1u;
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

        timer.stop();
        const F32 rasterMS = Time::MicrosecondsToMilliseconds<F32>(timer.get());
        Time::ProfileTimer hierarchy;
        hierarchy.start();
        U32 begin = 0;
        for ( U32 level = 0; level < 3; ++level )
        {
            const U32 width = n >> level;
            const U32 height = width / 2u;
            const U32 next = begin + width * height * width;
            for ( U32 z = 0; z < width; ++z )
            {
                for ( U32 y = 0; y < height; ++y )
                {
                    const U32 row = begin + width * (y + height * z);
                    const U32 parent = next + (width / 2u) * (y / 2u + (height / 2u) * (z / 2u));
                    for ( U32 x = 0; x < width; ++x )
                    {
                        if ( field[row+x] != 0u )
                        {
                            const U32 bit = (x & 1u) | ((y & 1u) << 1u) | ((z & 1u) << 2u);
                            field[parent+x/2u] |= 1u << bit;
                        }
                    }
                }
            }
            begin = next;
        }
        hierarchy.stop();
        Console::printfn( "[GI] mesh={} size={} bytes={} rasterMS={} hierarchyMS={}", name, n, words * sizeof(U32), rasterMS, Time::MicrosecondsToMilliseconds<F32>(hierarchy.get()) );
        world.ready.store( true );
    }
}
