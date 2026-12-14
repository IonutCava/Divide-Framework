// Copyright (c) 2026 DIVIDE-Studio
namespace Divide::GIPrototype
{
    // Surface cells use the upper 24 bits for a one-based submesh ID. Rebuild
    // the small table even on field cache hits so texture edits stay visible.
    void AppendMaterials( const Import::ImportData& mesh, vector<U32>& field, const bool war )
    {
        const U32 table = to_U32( field.size() );
        const U32 end = table + 1u + 4u * to_U32( mesh._subMeshData.size() );
        field.reserve( end + (war ? 65536u : 0u) );
        field.push_back( end ); // WarScene appends its terrain columns here.
        for ( const auto& sub : mesh._subMeshData )
        {
            const auto& material = sub._material;
            const auto tint = [&]( const TextureSlot slot, FColour3 colour )
            {
                const auto& tex = material._textures[to_base(slot)];
                FColour3 average;
                if ( !tex.textureName().empty() && ImageTools::AverageColour( tex.texturePath(), tex.textureName().c_str(), average ) )
                {
                    colour.r *= average.r * average.r;
                    colour.g *= average.g * average.g;
                    colour.b *= average.b * average.b;
                }
                return colour;
            };
            const auto base = material.baseColour();
            const FColour3 c = tint( TextureSlot::UNIT0, FColour3{ base.r, base.g, base.b } );
            const auto pack = []( F32 v ) { return to_U32( std::clamp( v, 0.f, 1.f ) * 255.f ); };
            field.push_back( pack(c.r) | (pack(c.g) << 8u) | (pack(c.b) << 16u) );
            const FColour3 emission = tint( TextureSlot::EMISSIVE, material.emissive() );
            field.push_back( std::bit_cast<U32>( emission.r ) );
            field.push_back( std::bit_cast<U32>( emission.g ) );
            field.push_back( std::bit_cast<U32>( emission.b ) );
            if ( emission.r > 0.f || emission.g > 0.f || emission.b > 0.f )
            {
                Console::printfn( "[GI] emitter={} radiance={} {} {}", material.name(), emission.r, emission.g, emission.b );
            }
        }
    }
}
