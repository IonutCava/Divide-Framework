/*
   Copyright (c) 2026 DIVIDE-Studio
   This file is part of DIVIDE Framework.
   SPDX-License-Identifier: MIT
*/

#pragma once
#ifndef DVD_DECAL_DEFINITION_ASSET_H_
#define DVD_DECAL_DEFINITION_ASSET_H_

#include "DecalTypes.h"

#include "Platform/File/Headers/ResourcePath.h"

namespace Divide
{
namespace XML
{
    class Node;
}

namespace Decals
{
    /// The texture arrays every decal samples from, in the order of a definition's layer fields
    enum class TextureArray : U8
    {
        /// sRGB albedo, alpha opacity
        COLOUR = 0u,
        /// RG tangent normal, B roughness, A height
        NORMAL,
        /// R occlusion, G metalness, B emissive mask
        SURFACE,
        COUNT
    };

    /// Internal marker for placeholder layers; contains ':' so IsDecalAssetName rejects it and it never collides with an authored filename
    inline constexpr std::string_view PLACEHOLDER_TEXTURE_MARKER = ":decal_placeholder";

    namespace Names
    {
        static const char* channel[] =
        {
            "albedo", "normal", "roughness", "metalness", "occlusion", "emissive", "NONE"
        };

        static const char* blendMode[] =
        {
            "ALPHA", "MULTIPLY", "ADD", "NONE"
        };

        static const char* textureArray[] =
        {
            "colour", "normal", "surface", "NONE"
        };
    }

    static_assert(std::size( Names::channel ) == to_base( Channel::COUNT ) + 1u, "Decal channel names out of sync");
    static_assert(std::size( Names::blendMode ) == to_base( BlendMode::COUNT ) + 1u, "Decal blend mode names out of sync");
    static_assert(std::size( Names::textureArray ) == to_base( TextureArray::COUNT ) + 1u, "Decal texture array names out of sync");

    /// COUNT for an unknown name
    [[nodiscard]] BlendMode StringToBlendMode( std::string_view name ) noexcept;

    /// True when name is a file name directly inside its folder: not empty, not "." or "..", and without path separators
    /// or a drive colon. Definition and texture names must pass, so content never reads outside the decal folders.
    [[nodiscard]] bool IsDecalAssetName( std::string_view name ) noexcept;

    /// The definition names among files: the stem of each ".xml" file whose stem passes IsDecalAssetName, sorted and
    /// without duplicates. The editor's definition picker lists these for the files in Paths::g_decalsLocation.
    void DefinitionNamesFromFiles( std::span<const ResourcePath> files, vector<Str<64>>& namesOut );

    [[nodiscard]] constexpr U16 TextureArraySize( const TextureArray array ) noexcept
    {
        switch ( array )
        {
            case TextureArray::COLOUR:  return Config::Decals::COLOUR_ARRAY_SIZE;
            case TextureArray::NORMAL:  return Config::Decals::NORMAL_ARRAY_SIZE;
            case TextureArray::SURFACE: return Config::Decals::SURFACE_ARRAY_SIZE;
            case TextureArray::COUNT:
            default: break;
        }
        return 0u;
    }

    /// A decal definition as authored in one descriptor file under Paths::g_decalsLocation. The definition's layers stay
    /// NO_LAYER until a pool builds its texture arrays.
    struct DefinitionAsset
    {
        /// File names under Paths::g_decalTexturesLocation in TextureArray order; empty when the definition does not use that array
        std::array<Str<64>, to_base( TextureArray::COUNT )> _textures{};
        /// The descriptor's file name without its extension. Decal components refer to the definition by this name.
        Str<64> _name{};
        Definition _definition{};
        /// The textures hold a sheet of columns x rows variants, numbered left to right from the top row
        U8 _sheetColumns{ 1u };
        U8 _sheetRows{ 1u };
    };

    /// Version written to and expected from descriptor files
    constexpr U32 DEFINITION_XML_VERSION = 1u;

    /// Reads a descriptor. A value that is missing keeps its default. A value that is invalid keeps its default and is
    /// described in errorOut; numbers must be finite. A texture name that fails IsDecalAssetName is kept, reported and never
    /// read, so its layer shows the missing-texture image. Returns false when any value was invalid; the asset is still usable.
    [[nodiscard]] bool LoadDefinitionXML( const XML::Node& root, DefinitionAsset& assetOut, string* errorOut = nullptr );
    /// Writes every field, so LoadDefinitionXML reads back the same asset. The name is the file name and is not written.
    void SaveDefinitionXML( const DefinitionAsset& asset, const XML::Node& root );

    /// UV scale (xy) and offset (zw) of one sheet cell. Variants past the last cell wrap around.
    [[nodiscard]] float4 SheetCellUVScaleOffset( U8 columns, U8 rows, U16 variant ) noexcept;

    using LayerFiles = std::array<vector<Str<64>>, to_base( TextureArray::COUNT )>;

    /// Gives every texture a layer in its array. Definitions that name the same file share its layer. filesOut lists each
    /// array's files in layer order. A texture past Config::Decals::MAX_ARRAY_LAYERS gets NO_LAYER. Returns the number of
    /// textures that did not fit.
    [[nodiscard]] U32 AssignTextureLayers( std::span<DefinitionAsset> assets, LayerFiles& filesOut );

    /// The layer field of a definition that belongs to array
    [[nodiscard]] U8& DefinitionLayer( Definition& definition, TextureArray array ) noexcept;
    [[nodiscard]] U8 DefinitionLayer( const Definition& definition, TextureArray array ) noexcept;
} // namespace Decals
} // namespace Divide

#endif //DVD_DECAL_DEFINITION_ASSET_H_
