// Copyright (c) 2026 DIVIDE-Studio

#pragma once
#ifndef DVD_GROUND_MATERIAL_H_
#define DVD_GROUND_MATERIAL_H_

#include "Platform/File/Headers/ResourcePath.h"

namespace Divide
{
    /// Square images that repeat without a seam. Only the colour is needed
    struct GroundMaterialSettings
    {
        string _name;
        string _colourFile;
        string _roughnessFile;
        string _normalFile;
        string _heightFile;
        F32    _roughness   = 0.85f; ///< Used without a roughness image
        bool   _isGreenDown = false; ///< Tells how the green channel of the normal image points

        bool operator==( const GroundMaterialSettings& ) const = default;
    };

    struct GroundMaterialFolder
    {
        ResourcePath _path;
        U16          _side = 0u; ///< Pixels along each side of its images
    };

    /// Shown to the user. nullptr if the images can be used
    [[nodiscard]] const char* GroundMaterialProblem( const GroundMaterialSettings& settings ) noexcept;
    /// Shown to the user. nullptr if a new ground material can have this name
    [[nodiscard]] const char* GroundMaterialNameProblem( std::string_view name );

    /// One for each texture quality
    [[nodiscard]] vector<GroundMaterialFolder> GroundMaterialFolders( std::string_view name );
    /// Fills new folders with the images a terrain layer uses. Leaves no folder behind if it fails. Slow: call it from a task
    [[nodiscard]] bool WriteGroundMaterial( const GroundMaterialSettings& settings, std::span<const GroundMaterialFolder> folders, string& errorOut );

    [[nodiscard]] vector<string> GroundMaterialNames();
    /// The folders in location that have a colour image. One without it was never finished
    [[nodiscard]] vector<string> GroundMaterialNames( const ResourcePath& location );
    /// The image of a material, or of "std_default" if there is none. One with the other extension only counts if the usual one is missing
    [[nodiscard]] ResourcePath GroundImage( const ResourcePath& location, std::string_view material, std::string_view image, std::string_view usualExtension );
}

#endif //DVD_GROUND_MATERIAL_H_
