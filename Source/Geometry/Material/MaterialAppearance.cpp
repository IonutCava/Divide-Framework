// Copyright (c) 2026 DIVIDE-Studio

#include "Headers/MaterialAppearance.h"

#include "Core/Resources/Headers/ResourceCache.h"

namespace Divide
{
    namespace
    {
        using Properties = Material::Properties;

        /// A pair of functions behind one name: the getter takes the properties, the setter also a value
        template<typename Getter, typename Setter>
        struct Access : Getter, Setter
        {
            using Getter::operator();
            using Setter::operator();
        };

        template<typename Getter, typename Setter>
        Access( Getter, Setter ) -> Access<Getter, Setter>;

        [[nodiscard]] auto DielectricSpecularAccess( const auto field )
        {
            return Access
            {
                [field]( const Properties& p ) { return p.dielectricSpecular().*field; },
                [field]( Properties& p, const auto& value )
                {
                    MaterialExtensions::DielectricSpecular specular = p.dielectricSpecular();
                    specular.*field = value;
                    p.dielectricSpecular( specular );
                }
            };
        }

        /// The vector types compare with a tolerance that would hide a small edit
        template<typename Value>
        [[nodiscard]] bool IsSame( const Value& lhs, const Value& rhs )
        {
            if constexpr ( requires { lhs._v; } )
            {
                return std::ranges::equal( lhs._v, rhs._v );
            }
            else
            {
                return lhs == rhs;
            }
        }

        template<typename Function>
        void ForEachSetting( Function&& function )
        {
            using enum MaterialSetting;

            function( SHADING_MODE,            []( auto& p, const auto&... value ) { return p.shadingMode( value... ); } );
            function( BASE_COLOUR,             []( auto& p, const auto&... value ) { return p.baseColour( value... ); } );
            function( EMISSIVE,                []( auto& p, const auto&... value ) { return p.emissive( value... ); } );
            function( AMBIENT,                 []( auto& p, const auto&... value ) { return p.ambient( value... ); } );
            function( SPECULAR,                []( auto& p, const auto&... value ) { return p.specular( value... ); } );
            function( SPECULAR_GLOSSINESS,     []( auto& p, const auto&... value ) { return p.specGloss( value... ); } );
            function( METALLIC,                []( auto& p, const auto&... value ) { return p.metallic( value... ); } );
            function( ROUGHNESS,               []( auto& p, const auto&... value ) { return p.roughness( value... ); } );
            function( OCCLUSION,               []( auto& p, const auto&... value ) { return p.occlusion( value... ); } );
            function( OCCLUSION_STRENGTH,      []( auto& p, const auto&... value ) { return p.occlusionStrength( value... ); } );
            function( NORMAL_SCALE,            []( auto& p, const auto&... value ) { return p.normalScale( value... ); } );
            function( BUMP_METHOD,             []( auto& p, const auto&... value ) { return p.bumpMethod( value... ); } );
            function( PARALLAX_FACTOR,         []( auto& p, const auto&... value ) { return p.parallaxFactor( value... ); } );
            function( PARALLAX_SELF_SHADOW,    []( auto& p, const auto&... value ) { return p.parallaxSelfShadow( value... ); } );
            function( PARALLAX_DEPTH_OFFSET,   []( auto& p, const auto&... value ) { return p.parallaxDepthOffset( value... ); } );
            function( PARALLAX_CLIP_UV,        []( auto& p, const auto&... value ) { return p.parallaxClipUV( value... ); } );
            function( PARALLAX_CURVATURE,      []( auto& p, const auto&... value ) { return p.parallaxCurvature( value... ); } );
            function( TRANSMISSION,            []( auto& p, const auto&... value ) { return p.transmission( value... ); } );
            function( ALPHA_CUTOFF,            []( auto& p, const auto&... value ) { return p.alphaCutoff( value... ); } );
            function( ALBEDO_ALPHA_IS_OPACITY, []( auto& p, const auto&... value ) { return p.albedoAlphaIsOpacity( value... ); } );
            function( DOUBLE_SIDED,            []( auto& p, const auto&... value ) { return p.doubleSided( value... ); } );
            function( RECEIVES_SHADOWS,        []( auto& p, const auto&... value ) { return p.receivesShadows( value... ); } );
            function( SPECULAR_ANTI_ALIASING,  []( auto& p, const auto&... value ) { return p.specularAntiAliasing( value... ); } );
            function( REFLECTOR_TYPE,          []( auto& p, const auto&... value ) { return p.reflectorType( value... ); } );
            function( ROUGH_REFLECTIONS,       []( auto& p, const auto&... value ) { return p.roughReflections( value... ); } );
            function( REFRACTOR_TYPE,          []( auto& p, const auto&... value ) { return p.refractorType( value... ); } );

            function( SPECULAR_FACTOR, DielectricSpecularAccess( &MaterialExtensions::DielectricSpecular::_factor ) );
            function( IOR,             DielectricSpecularAccess( &MaterialExtensions::DielectricSpecular::_ior ) );
            function( SPECULAR_TINT,   DielectricSpecularAccess( &MaterialExtensions::DielectricSpecular::_colour ) );
            function( TRANSPARENCY, Access{
                []( const Properties& p ) { return p.overrides().transparencyEnabled(); },
                []( Properties& p, const bool value ) { p.toggleTransparency( value ); } } );
            function( ALPHA_DISCARD, Access{
                []( const Properties& p ) { return p.overrides().useAlphaDiscard(); },
                []( Properties& p, const bool value ) { p.useAlphaDiscard( value ); } } );
            function( IGNORE_ALBEDO_ALPHA, Access{
                []( const Properties& p ) { return p.overrides().ignoreTexDiffuseAlpha(); },
                []( Properties& p, const bool value ) { p.ignoreTexDiffuseAlpha( value ); } } );
            // No value while the images decide
            function( ALPHA_TEST, Access{
                []( const Properties& p )
                {
                    const Properties::Overrides& overrides = p.overrides();
                    return overrides.alphaModeFromContent() ? std::optional<bool>{} : std::optional<bool>{ overrides.alphaTested() };
                },
                []( Properties& p, const std::optional<bool> value )
                {
                    if ( value.has_value() )
                    {
                        p.alphaTested( *value );
                    }
                    else
                    {
                        p.alphaModeFromContent( true );
                    }
                } } );
            // No value while the mask follows the skinning mode
            function( DECAL_LAYERS, Access{
                []( const Properties& p )
                {
                    return p.decalLayerMaskAuthored() ? std::optional<U8>{ p.decalLayerMask() } : std::optional<U8>{};
                },
                []( Properties& p, const std::optional<U8> value )
                {
                    if ( value.has_value() )
                    {
                        p.decalLayerMask( *value );
                    }
                    else
                    {
                        p.inheritDecalLayerMask();
                    }
                } } );
        }

        template<typename Function>
        void ForEachSlot( Function&& function )
        {
            for ( U8 i = 0u; i < to_base( TextureSlot::COUNT ); ++i )
            {
                function( static_cast<TextureSlot>( i ) );
            }
        }
    }

    MaterialAppearance::MaterialAppearance( const Material& material )
        : _properties( material.properties() )
        , _baseMaterial( material.baseMaterial() )
        , _usesStandardShaders( material.usesStandardShaders() )
    {
        ForEachSlot( [this, &material]( const TextureSlot slot )
        {
            Image& image = _images[to_base( slot )];
            image = ReadImage( material, slot );
            if ( image._texture != INVALID_HANDLE<Texture> )
            {
                image._texture = GetResourceRef( image._texture );
            }
        } );
    }

    MaterialAppearance::~MaterialAppearance()
    {
        for ( Image& image : _images )
        {
            DestroyResource( image._texture );
        }
    }

    void MaterialAppearance::applyTo( Material& material, const U64 settings ) const
    {
        const U64 changes = settings & changedSettings( material );

        ForEachSetting( [this, changes, &properties = material.properties()]( const MaterialSetting setting, const auto access )
        {
            if ( ( changes & MaterialSettingBit( setting ) ) != 0u )
            {
                access( properties, access( _properties ) );
            }
        } );

        ForEachSlot( [this, changes, &material]( const TextureSlot slot )
        {
            if ( ( changes & MaterialSettingBit( slot ) ) == 0u )
            {
                return;
            }

            const Image& image = _images[to_base( slot )];
            const Handle<Texture> texture = image._texture != INVALID_HANDLE<Texture> ? GetResourceRef( image._texture ) : INVALID_HANDLE<Texture>;
            if ( material.overrideTexture( slot, texture, image._sampler, image._operation, image._useInGeometryPasses ) )
            {
                material.setTextureUVMapping( slot, image._uvSet, image._uvTransform );
            }
        } );
    }

    bool MaterialAppearance::fits( const Material& material ) const noexcept
    {
        const bool sameOrigin = _baseMaterial != INVALID_HANDLE<Material> && _baseMaterial == material.baseMaterial();
        return sameOrigin || ( _usesStandardShaders && material.usesStandardShaders() );
    }

    U64 MaterialAppearance::changedSettings( const Material& material ) const
    {
        U64 changes = 0u;
        ForEachSetting( [this, &changes, &properties = material.properties()]( const MaterialSetting setting, const auto access )
        {
            if ( !IsSame( access( properties ), access( _properties ) ) )
            {
                changes |= MaterialSettingBit( setting );
            }
        } );

        ForEachSlot( [this, &changes, &material]( const TextureSlot slot )
        {
            if ( !( ReadImage( material, slot ) == _images[to_base( slot )] ) )
            {
                changes |= MaterialSettingBit( slot );
            }
        } );
        return changes;
    }

    MaterialAppearance::Image MaterialAppearance::ReadImage( const Material& material, const TextureSlot slot )
    {
        const Material::TextureInfo& info = material.getTextureInfo( slot );
        if ( info._ptr == INVALID_HANDLE<Texture> )
        {
            return {};
        }

        return Image
        {
            ._sampler             = info._sampler,
            ._uvTransform         = info._uvTransform,
            ._texture             = info._ptr,
            ._operation           = info._operation,
            ._uvSet               = info._uvSet,
            ._useInGeometryPasses = info._useInGeometryPasses
        };
    }
} //namespace Divide
