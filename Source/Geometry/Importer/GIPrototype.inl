// Copyright (c) 2026 DIVIDE-Studio
// Throwaway import experiment. One static asset per fixture, with its node hierarchy flattened.
#include <meshoptimizer.h>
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
        auto& field = world.cells;
        AppendMaterials( mesh, field );
        vector<F32> positions;
        vector<U32> indices;
        vector<I32> materials;
        const auto visit = [&]( const auto& self, const MeshNodeData& node, const mat4<F32>& parent ) -> void
        {
            for ( const U32 id : node._meshIndices )
            {
                const auto& sub = mesh._subMeshData[id];
                if ( sub._material.alphaMode() == Import::AlphaMode::BLENDED || sub._boneCount )
                {
                    continue;
                }
                const I32 surface = to_I32(id + 1u);
                auto pos = [&]( U32 i )
                {
                    float3 p = parent.transformCoord( mesh._vertexBuffer->getPosition( i ) );
                    if ( city )
                    {
                        p = float3{ p.x, p.z, -p.y } * 0.0254f;
                    }
                    else if ( scene == "WarScene" )
                    {
                        p = float3{ .610684f*p.x - .791874f*p.z, p.y, .791874f*p.x + .610684f*p.z } * .03f + float3{749.f,6.4f,48.f};
                    }
                    else if ( !grey ) p *= .016f;
                    indices.push_back( to_U32(indices.size()) );
                    materials.push_back( surface );
                    positions.push_back( p.x );
                    positions.push_back( p.y );
                    positions.push_back( p.z );
                };
                for ( const uint3& tri : sub._triangles[0] )
                {
                    pos( tri.x );
                    pos( tri.y );
                    pos( tri.z );
                }
            }
            for ( const auto& child : node._children )
            {
                self( self, child, parent * child._transform );
            }
        };
        visit( visit, mesh._nodeData, MAT4_IDENTITY );
        const size_t original = indices.size();
        const size_t budget = 3u * std::clamp(Setting("DVD_GI_TRIANGLES",4096u),512u,48000u);
        if ( !grey && original > budget )
        {
            vector<U32> result(original);
            const size_t size = meshopt_simplifySloppy( result.data(), indices.data(), original, positions.data(),
                                                       original, 3*sizeof(F32), nullptr, budget, 1.f );
            result.resize( size );
            indices.swap( result );
        }
        const auto vertex = [&]( const size_t i )
        {
            const U32 k = indices[i]*3;
            return float3{positions[k],positions[k+1],positions[k+2]};
        };
        for ( size_t i=0; i<indices.size(); i+=3 )
        {
            world.triangle( vertex(i), vertex(i+1), vertex(i+2), materials[indices[i]] );
        }
        timer.stop();
        Console::printfn("[GI] raster mesh={} source={} proxy={} prepMS={}", name, original/3, world.triangles, Time::MicrosecondsToMilliseconds<F32>(timer.get()));
        world.ready.store( true );
    }
}
