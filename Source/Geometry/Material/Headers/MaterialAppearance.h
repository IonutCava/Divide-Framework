// Copyright (c) 2026 DIVIDE-Studio

#pragma once
#ifndef DVD_MATERIAL_APPEARANCE_H_
#define DVD_MATERIAL_APPEARANCE_H_

#include "Material.h"

namespace Divide
{
    enum class MaterialSetting : U8
    {
        SHADING_MODE,
        BASE_COLOUR,
        EMISSIVE,
        AMBIENT,
        SPECULAR,
        SPECULAR_GLOSSINESS,
        SPECULAR_FACTOR,
        IOR,
        SPECULAR_TINT,
        METALLIC,
        ROUGHNESS,
        OCCLUSION,
        OCCLUSION_STRENGTH,
        NORMAL_SCALE,
        BUMP_METHOD,
        PARALLAX_FACTOR,
        PARALLAX_SELF_SHADOW,
        PARALLAX_DEPTH_OFFSET,
        PARALLAX_CLIP_UV,
        PARALLAX_CURVATURE,
        TRANSMISSION,
        TRANSPARENCY,
        ALPHA_DISCARD,
        ALPHA_TEST,
        ALPHA_CUTOFF,
        IGNORE_ALBEDO_ALPHA,
        ALBEDO_ALPHA_IS_OPACITY,
        DOUBLE_SIDED,
        RECEIVES_SHADOWS,
        DECAL_LAYERS,
        SPECULAR_ANTI_ALIASING,
        REFLECTOR_TYPE,
        ROUGH_REFLECTIONS,
        REFRACTOR_TYPE,
        COUNT
    };

    [[nodiscard]] constexpr U64 MaterialSettingBit( const MaterialSetting setting ) noexcept
    {
        return U64{ 1u } << to_base( setting );
    }

    /// The image of a slot, together with its operation, sampler and UV mapping
    [[nodiscard]] constexpr U64 MaterialSettingBit( const TextureSlot image ) noexcept
    {
        return U64{ 1u } << ( to_base( MaterialSetting::COUNT ) + to_base( image ) );
    }

    static_assert( to_base( MaterialSetting::COUNT ) + to_base( TextureSlot::COUNT ) <= 64u );

    /// What a material looked like when this was created, to compare it, bring it back or give it to another material. Leaves out what
    /// belongs to the mesh (attributes, skinning, vertex colours) or to its placement, and the render states. Keeps the images loaded.
    /// Main thread only
    class MaterialAppearance final : NonCopyable, NonMovable
    {
    public:
        static constexpr U64 ALL_SETTINGS = U64_MAX;

        explicit MaterialAppearance( const Material& material );
        ~MaterialAppearance();

        /// Changes only the chosen settings that differ
        void applyTo( Material& material, U64 settings = ALL_SETTINGS ) const;

        /// False if either has shaders of its own, which use the textures in their own way, unless both started as the same material
        [[nodiscard]] bool fits( const Material& material ) const noexcept;

        /// The settings in which the material differs now
        [[nodiscard]] U64 changedSettings( const Material& material ) const;

        [[nodiscard]] const Material::Properties& properties() const noexcept { return _properties; }

    private:
        struct Image
        {
            SamplerDescriptor _sampler{};
            UVTransform _uvTransform{};
            Handle<Texture> _texture{ INVALID_HANDLE<Texture> };
            TextureOperation _operation{ TextureOperation::NONE };
            U8 _uvSet{ 0u };
            bool _useInGeometryPasses{ false };

            [[nodiscard]] bool operator==( const Image& ) const = default;
        };

        [[nodiscard]] static Image ReadImage( const Material& material, TextureSlot slot );

        Material::Properties _properties;
        std::array<Image, to_base( TextureSlot::COUNT )> _images;
        Handle<Material> _baseMaterial{ INVALID_HANDLE<Material> };
        bool _usesStandardShaders{ true };
    };
} //namespace Divide

#endif //DVD_MATERIAL_APPEARANCE_H_
