// Copyright (c) 2026 DIVIDE-Studio

#pragma once
#ifndef DVD_TERRAIN_FOLDER_H_
#define DVD_TERRAIN_FOLDER_H_

#include "Utility/Headers/XMLNode.h"

namespace Divide
{
    struct TerrainGroundLayer
    {
        string _material;             ///< A folder shared by the climates locations. Empty hides the channel
        float2 _tileSize{ 4.f, 4.f }; ///< Metres

        bool operator==( const TerrainGroundLayer& ) const = default;
    };

    struct TerrainBlendMap
    {
        string                            _file;            ///< Name in the terrain's folder. Empty for a blend map that is not in it yet
        string                            _source;          ///< Image to import. Empty keeps the file, or shows the red channel everywhere if there is none
        std::array<TerrainGroundLayer, 4> _layers{};        ///< Red, green, blue and alpha
        U32                               _index = U32_MAX; ///< Place in the terrain's files. U32_MAX for a blend map that is not in them yet

        bool operator==( const TerrainBlendMap& ) const = default;
    };

    enum class TerrainHeightSource : U8
    {
        CURRENT = 0, ///< The heights in the terrain's folder
        FLAT,        ///< The lowest altitude everywhere
        FILE
    };

    /// What the editor can change about a terrain. The rest of its folder stays as it is
    struct TerrainSettings
    {
        vector<TerrainBlendMap> _blendMaps;
        string                  _heightFile;          ///< An image, or square 16-bit little-endian RAW samples
        float2                  _altitudeRange{ 0.f, 50.f };
        U16                     _side         = 512u; ///< Height samples and metres along each side
        TerrainHeightSource     _heightSource = TerrainHeightSource::CURRENT;

        bool operator==( const TerrainSettings& ) const = default;
    };

    struct TerrainFile
    {
        string       _name;
        vector<Byte> _bytes;
        bool         _exists = true;
    };

    /// Shown to the user. nullptr if a terrain can be made from the settings
    [[nodiscard]] const char* TerrainSettingsProblem( const TerrainSettings& settings ) noexcept;
    /// Sorted
    [[nodiscard]] vector<string> SubfolderNames( const ResourcePath& folder );
    /// Shown to the user. nullptr if every system can have a folder with this name and it is not one of the taken ones
    [[nodiscard]] const char* FolderNameProblem( std::string_view name, const vector<string>& taken );
    /// Shown to the user. nullptr if a new terrain folder can have this name
    [[nodiscard]] const char* TerrainNameProblem( std::string_view name );
    /// Turns any text into a folder name that works on every system, short enough to add a number. It may be taken
    [[nodiscard]] string UsableFolderName( std::string_view text );

    [[nodiscard]] TerrainSettings ReadTerrainSettings( const XML::Node& descriptor, const XML::Node& alphaMaps );
    /// Changes only what differs, so elements and comments the settings do not cover survive
    void WriteTerrainSettings( const TerrainSettings& settings, const XML::Node& descriptor, const XML::Node& alphaMaps );

    /// Returns false for files that are missing or describe a terrain that isn't square
    [[nodiscard]] bool LoadTerrainSettings( const ResourcePath& folder, TerrainSettings& settingsOut );
    /// Lists every file of the folder that the settings change, with its new content. Writes nothing. Slow: call it from a task
    [[nodiscard]] bool BuildTerrainFiles( const ResourcePath& folder, const TerrainSettings& settings, vector<TerrainFile>& filesOut, string& errorOut );
    /// Puts the files in the folder and leaves what they replaced in files. Puts the old files back if it fails, or names the ones it can't
    [[nodiscard]] bool SwapTerrainFiles( const ResourcePath& folder, vector<TerrainFile>& files, string& errorOut );
    /// Makes a new folder from the source folder and the settings. Leaves nothing behind if it fails. Slow: call it from a task
    [[nodiscard]] bool CopyTerrainFolder( const ResourcePath& source, const ResourcePath& target, const TerrainSettings& settings, string& errorOut );

    /// Names in Paths::g_heightmapLocation
    [[nodiscard]] vector<string> TerrainFolderNames();
}

#endif //DVD_TERRAIN_FOLDER_H_
