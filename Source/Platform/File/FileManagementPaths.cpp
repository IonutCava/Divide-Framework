
#include "Core/Headers/Configuration.h"
#include "Core/Headers/PlatformContext.h"
#include "Headers/FileManagement.h"

namespace Divide {

ResourcePath Paths::g_logPath;

ResourcePath Paths::g_screenshotPath;
ResourcePath Paths::g_assetsLocation;
ResourcePath Paths::g_modelsLocation;
ResourcePath Paths::g_shadersLocation;
ResourcePath Paths::g_texturesLocation;
ResourcePath Paths::g_proceduralTexturesLocation;
ResourcePath Paths::g_heightmapLocation;
ResourcePath Paths::g_climatesLowResLocation;
ResourcePath Paths::g_climatesMedResLocation;
ResourcePath Paths::g_climatesHighResLocation;
ResourcePath Paths::g_xmlDataLocation;
ResourcePath Paths::g_scenesLocation;
ResourcePath Paths::g_projectLocalisationLocation;
ResourcePath Paths::g_projectsLocation;

ResourcePath Paths::g_userDataLocation;
ResourcePath Paths::g_saveLocation;
ResourcePath Paths::g_nodesSaveLocation;
ResourcePath Paths::g_imagesLocation;
ResourcePath Paths::g_materialsLocation;
ResourcePath Paths::g_decalsLocation;
ResourcePath Paths::g_decalTexturesLocation;
ResourcePath Paths::g_nodeTemplatesLocation;
ResourcePath Paths::g_navMeshesLocation;
ResourcePath Paths::g_GUILocation;
ResourcePath Paths::g_fontsPath;
ResourcePath Paths::g_iconsPath;
ResourcePath Paths::g_soundsLocation;
ResourcePath Paths::g_musicLocation;
ResourcePath Paths::g_localisationPath;
ResourcePath Paths::g_cacheLocation;
ResourcePath Paths::g_buildTypeLocation;
ResourcePath Paths::g_terrainCacheLocation;
ResourcePath Paths::g_geometryCacheLocation;
ResourcePath Paths::g_collisionMeshCacheLocation;

ResourcePath Paths::Editor::g_saveLocation;

ResourcePath Paths::Scripts::g_scriptsLocation;
ResourcePath Paths::Scripts::g_scriptsAtomsLocation;

ResourcePath Paths::Textures::g_metadataLocation;
Str<8> Paths::Textures::g_ddsExtension;

ResourcePath Paths::Shaders::g_cacheLocation;
ResourcePath Paths::Shaders::g_cacheLocationGL;
ResourcePath Paths::Shaders::g_cacheLocationVK;
ResourcePath Paths::Shaders::g_cacheLocationText;
ResourcePath Paths::Shaders::g_cacheLocationSpv;
ResourcePath Paths::Shaders::g_cacheLocationRefl;
ResourcePath Paths::Shaders::g_cacheLocationBin;

Str<8> Paths::Shaders::g_ReflectionExt;
Str<8> Paths::Shaders::g_SPIRVExt;
ResourcePath Paths::Shaders::g_SPIRVShaderLoc;

// these must match the last 4 characters of the atom file
Str<8> Paths::Shaders::GLSL::g_fragAtomExt;
Str<8> Paths::Shaders::GLSL::g_vertAtomExt;
Str<8> Paths::Shaders::GLSL::g_geomAtomExt;
Str<8> Paths::Shaders::GLSL::g_tescAtomExt;
Str<8> Paths::Shaders::GLSL::g_teseAtomExt;
Str<8> Paths::Shaders::GLSL::g_compAtomExt;
Str<8> Paths::Shaders::GLSL::g_meshAtomExt;
Str<8> Paths::Shaders::GLSL::g_taskAtomExt;
Str<8> Paths::Shaders::GLSL::g_comnAtomExt;

ResourcePath Paths::Shaders::GLSL::g_GLSLShaderLoc;
// Atom folder names in parent shader folder
ResourcePath Paths::Shaders::GLSL::g_fragAtomLoc;
ResourcePath Paths::Shaders::GLSL::g_vertAtomLoc;
ResourcePath Paths::Shaders::GLSL::g_geomAtomLoc;
ResourcePath Paths::Shaders::GLSL::g_tescAtomLoc;
ResourcePath Paths::Shaders::GLSL::g_teseAtomLoc;
ResourcePath Paths::Shaders::GLSL::g_compAtomLoc;
ResourcePath Paths::Shaders::GLSL::g_meshAtomLoc;
ResourcePath Paths::Shaders::GLSL::g_taskAtomLoc;
ResourcePath Paths::Shaders::GLSL::g_comnAtomLoc;

ErrorCode Paths::initPaths()
{
    const ResourcePath output{ "Output" };
    g_logPath          = output / "Logs";
    g_cacheLocation    = output / "Cache";
    g_xmlDataLocation  = ResourcePath{ "Config" };
    g_userDataLocation = ResourcePath{ "UserData" };
    g_screenshotPath   = g_userDataLocation / "Screenshots";
    g_saveLocation     = g_userDataLocation / "Saves";
    g_projectsLocation = ResourcePath{ "Projects" };
    g_assetsLocation   = ResourcePath{ "Assets" };
    g_localisationPath = g_assetsLocation / "Localisation";

    g_terrainCacheLocation       = g_cacheLocation / "terrain";
    g_geometryCacheLocation      = g_cacheLocation / "geometry";
    g_collisionMeshCacheLocation = g_cacheLocation / "collisionmeshes";

    g_modelsLocation    = g_assetsLocation / "Models";
    g_shadersLocation   = g_assetsLocation / "Shaders";
    g_imagesLocation    = g_assetsLocation / "MiscImages";
    g_materialsLocation = g_assetsLocation / "Materials";
    g_GUILocation       = g_assetsLocation / "GUI";
    g_iconsPath         = g_assetsLocation / "Icons";
    g_soundsLocation    = g_assetsLocation / "Sounds";
    g_musicLocation     = g_assetsLocation / "Music";
    g_texturesLocation  = g_assetsLocation / "Textures";
    g_heightmapLocation = g_assetsLocation / "Terrain";
    g_decalsLocation    = g_assetsLocation / "Decals";

    g_decalTexturesLocation = g_decalsLocation / "textures";
    g_nodeTemplatesLocation = g_assetsLocation / "NodeTemplates";

    g_fontsPath = g_GUILocation / "fonts";

    g_proceduralTexturesLocation = g_texturesLocation / "proctextures";

    g_climatesLowResLocation  = g_heightmapLocation / "climates_05k";
    g_climatesMedResLocation  = g_heightmapLocation / "climates_1k";
    g_climatesHighResLocation = g_heightmapLocation / "climates_4k";

    // Project dependent
    g_scenesLocation              = ResourcePath( "Scenes" );
    g_projectLocalisationLocation = ResourcePath( "Localisation" );

    // Scene dependent
    g_navMeshesLocation = ResourcePath("NavMeshes");
    g_nodesSaveLocation = ResourcePath("nodes");

    if constexpr(Config::Build::IS_DEBUG_BUILD)
    {
        g_buildTypeLocation = ResourcePath("Debug");
    }
    else if constexpr(Config::Build::IS_PROFILE_BUILD)
    {
        g_buildTypeLocation = ResourcePath("Profile");
    }
    else
    {
        g_buildTypeLocation = ResourcePath("Release");
    }

    Scripts::g_scriptsLocation      = g_assetsLocation / "Scripts";
    Scripts::g_scriptsAtomsLocation = Scripts::g_scriptsLocation / "atoms";

    Editor::g_saveLocation        = ResourcePath("Editor");

    // One root per cache version, so a stale-stamp cleanup never touches another version's entries or staging files
    Textures::g_metadataLocation = g_cacheLocation / Util::StringFormat( "texturedata_v{}", Config::TextureCache::VERSION );
    Textures::g_ddsExtension = "dds";

    Shaders::g_cacheLocation     = g_cacheLocation / "Shaders";

    Shaders::g_cacheLocationGL   = ResourcePath("OpenGL");
    Shaders::g_cacheLocationVK   = ResourcePath("Vulkan");
    Shaders::g_cacheLocationText = ResourcePath("Text");
    Shaders::g_cacheLocationSpv  = ResourcePath("SPV");
    Shaders::g_cacheLocationRefl = ResourcePath("Refl");
    Shaders::g_cacheLocationBin  = ResourcePath("Bin");

    Shaders::g_ReflectionExt = "refl";
    Shaders::g_SPIRVExt = "spv";
    Shaders::g_SPIRVShaderLoc = ResourcePath("spirv");

    // these must match the last 4 characters of the atom file
    Shaders::GLSL::g_fragAtomExt = "frag";
    Shaders::GLSL::g_vertAtomExt = "vert";
    Shaders::GLSL::g_geomAtomExt = "geom";
    Shaders::GLSL::g_tescAtomExt = "tesc";
    Shaders::GLSL::g_teseAtomExt = "tese";
    Shaders::GLSL::g_compAtomExt = "comp";
    Shaders::GLSL::g_meshAtomExt = "mesh";
    Shaders::GLSL::g_taskAtomExt = "task";
    Shaders::GLSL::g_comnAtomExt = "cmn";

    Shaders::GLSL::g_GLSLShaderLoc = g_shadersLocation / "glsl";
    // Atom folder names in parent shader folder
    Shaders::GLSL::g_fragAtomLoc = Shaders::GLSL::g_GLSLShaderLoc / "fragmentatoms";
    Shaders::GLSL::g_vertAtomLoc = Shaders::GLSL::g_GLSLShaderLoc / "vertexatoms";
    Shaders::GLSL::g_geomAtomLoc = Shaders::GLSL::g_GLSLShaderLoc / "geometryatoms";
    Shaders::GLSL::g_tescAtomLoc = Shaders::GLSL::g_GLSLShaderLoc / "tessellationcatoms";
    Shaders::GLSL::g_teseAtomLoc = Shaders::GLSL::g_GLSLShaderLoc / "tessellationeatoms";
    Shaders::GLSL::g_compAtomLoc = Shaders::GLSL::g_GLSLShaderLoc / "computeatoms";
    Shaders::GLSL::g_meshAtomLoc = Shaders::GLSL::g_GLSLShaderLoc / "meshatoms";
    Shaders::GLSL::g_taskAtomLoc = Shaders::GLSL::g_GLSLShaderLoc / "taskatoms";
    Shaders::GLSL::g_comnAtomLoc = Shaders::GLSL::g_GLSLShaderLoc / "common";

    if ( !pathExists( g_xmlDataLocation ) ||
         !pathExists( g_projectsLocation ) ||
         !pathExists( g_assetsLocation ) ||
         !pathExists( g_localisationPath ) ||
         createDirectory( g_logPath ) != FileError::NONE ||
         createDirectory( g_cacheLocation ) != FileError::NONE )
    {
        return ErrorCode::PATHS_ERROR;
    }

    return ErrorCode::NO_ERR;
}

} //namespace Divide
