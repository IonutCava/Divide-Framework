

#include "Headers/Sky.h"
#include "Headers/CloudShadowMap.h"

#include "Core/Headers/Configuration.h"
#include "Core/Headers/PlatformContext.h"
#include "Core/Resources/Headers/ResourceCache.h"
#include "Headers/Sun.h"

#include "Managers/Headers/ProjectManager.h"
#include "Platform/Video/Headers/GFXDevice.h"
#include "Geometry/Material/Headers/Material.h"
#include "Platform/File/Headers/FileManagement.h"
#include "Platform/Video/Headers/RenderPackage.h"
#include "Platform/Video/Headers/RenderStateBlock.h"
#include "Geometry/Shapes/Predefined/Headers/Sphere3D.h"
#include "Rendering/Lighting/Headers/Light.h"
#include "Scenes/Headers/SceneEnvironmentProbePool.h"

#include "ECS/Components/Headers/RenderingComponent.h"
#include "ECS/Components/Headers/BoundsComponent.h"
#include "Utility/Headers/Localization.h"

DISABLE_MSVC_WARNING_PUSH(4505)

#include <TileableVolumeNoise.h>
#include <CurlNoise/Curl.h>

DISABLE_NON_MSVC_WARNING_PUSH("switch-default")

#ifndef STBI_INCLUDE_STB_IMAGE_WRITE_H
#define STB_IMAGE_WRITE_IMPLEMENTATION
#define STB_IMAGE_WRITE_STATIC
#include <stb_image_write.h>
#include <stb_image.h>
#endif //STBI_INCLUDE_STB_IMAGE_WRITE_H

DISABLE_NON_MSVC_WARNING_POP()
DISABLE_MSVC_WARNING_POP()

namespace Divide
{
    namespace
    {
        constexpr bool g_alwaysGenerateWeatherTextures = false;
        constexpr bool g_useGroundTruthTextures = !g_alwaysGenerateWeatherTextures && false;

        const auto procLocation = []()
        {
            return Paths::g_proceduralTexturesLocation / (g_useGroundTruthTextures ? "ground_truth" : "");
        };

        const string curlTexName{ "curlnoise.bmp" };
        const string weatherTexName{ "weather.bmp" };
        const string worlTexName{ "worlnoise.bmp" };
        const string perlWorlTexName{ "perlworlnoise.tga" };

        constexpr I32 worleySlices = 32, perlinWorleySlices = 128;

        void GenerateCurlNoise( const char* fileName, const I32 width, const I32 height )
        {
            Byte* data = new Byte[width * height * 4];
            memset( data, 255, width * height * 4u );

            constexpr F32 frequency[] = { 8.0f, 6.0f, 4.0f };

            for ( I32 i = 0; i < width * height * 4; i += 4 )
            {
                const Vectormath::Aos::Vector3 pos
                {
                    to_F32( (i / 4) % width ) / width,
                    to_F32( ((i / 4) / height) ) / height,
                    height / 10000.f
                };
                for ( U8 pass = 0u; pass < 3; ++pass )
                {
                    CurlNoise::SetCurlSettings( false, frequency[pass], 3, 2.f, 0.5f );
                    const auto res = CurlNoise::ComputeCurlNoBoundaries( pos );
                    const float3 curl = Normalized( float3{res.val[0], res.val[1], res.val[2]} );
                    const F32 cellFBM0 = curl.r * 0.5f + curl.g * 0.35f + curl.b * 0.15f;

                    data[i + pass] = to_byte( cellFBM0 * 128.f + 127.f );
                }
            }

            stbi_write_bmp( fileName, width, height, 4, data );
            delete[] data;
        }

        void GeneratePerlinNoise( const char* fileName, const I32 width, const I32 height )
        {
            const auto smoothstep = []( const F32 edge0, const F32 edge1, const F32 x )
            {
                const F32 t = std::min( std::max( (x - edge0) / (edge1 - edge0), 0.0f ), 1.0f );
                return t * t * (3.f - 2.f * t);
            };


            Byte* data = new Byte[width * height * 4];
            memset( data, 255, width * height * 4u );

            for ( I32 i = 0; i < width * height * 4; i += 4 )
            {
                const glm::vec3 pos = glm::vec3( to_F32( (i / 4) % width ) / to_F32( width ),
                                                 to_F32( (i / 4) / height ) / to_F32( height ),
                                                 0.051f );
                const glm::vec3 offset1 = glm::vec3( 0.f, 0.f, 581.163f );
                const glm::vec3 offset2 = glm::vec3( 0.f, 0.f, 1245.463f );

                const F32 perlinNoise = Tileable3dNoise::PerlinNoise( pos, 8, 3 );
                const F32 perlinNoise2 = Tileable3dNoise::PerlinNoise( pos + offset1, 8, 3 );
                F32 perlinNoise3 = Tileable3dNoise::PerlinNoise( pos + offset2, 2, 3 );
                perlinNoise3 = std::min( 1.f, (smoothstep( 0.45f, 0.8f, perlinNoise3 ) + smoothstep( 0.25f, 0.45f, perlinNoise3 ) * 0.5f) );
                data[i + 0] = to_byte( perlinNoise * 128.f + 127.f );
                data[i + 1] = to_byte( smoothstep( 0.5f, 0.7f, perlinNoise2 ) * 255.f );
                data[i + 2] = to_byte( perlinNoise3 * 255.f );
            }
            stbi_write_bmp( fileName, width, height, 4, data );
            delete[] data;
        }

        // Volume slices are stored side by side in one image, so the file's row order is the volume's memory order
        [[nodiscard]] bool LoadNoiseVolume( PlatformContext& context, const std::string_view fileName, const I32 slices, ImageTools::ImageData& volumeOut )
        {
            ImageTools::ImportOptions options{};
            options._alphaChannelTransparency = false;
            options._applyImageOrigin = false;
            options._skipMipMaps = true;
            options._waitForDDSConversion = true;
            options._outputFormat = ImageTools::ImageOutputFormat::UNCOMPRESSED;

            ImageTools::ImageData strip;
            if ( !strip.loadFromFile( context, false, 0u, 0u, procLocation(), fileName, options ) ||
                 strip.format() != GFXImageFormat::RGBA || strip.dataType() != GFXDataFormat::UNSIGNED_BYTE )
            {
                return false;
            }

            const vec3<U16>& dimensions = strip.dimensions( 0u, 0u );
            const size_t byteCount = to_size( dimensions.x ) * dimensions.y * 4u;
            return volumeOut.loadFromMemory( { static_cast<const Byte*>(strip.data( 0u, 0u )), byteCount },
                                             vec3<U16>( to_U16( dimensions.x / slices ), dimensions.y, to_U16( slices ) ), 1u, 4u );
        }

        [[nodiscard]] Handle<Texture> CreateNoiseVolume( PlatformContext& context,
                                                         const ResourceDescriptor<Texture>& descriptor,
                                                         const std::string_view fileName,
                                                         const I32 slices )
        {
            bool wasInCache = false;
            const Handle<Texture> volume = CreateResource( descriptor, wasInCache );
            // The sky of the scene on screen can still be using it
            if ( !wasInCache )
            {
                ImageTools::ImageData imageData = {};
                DIVIDE_EXPECTED_CALL( LoadNoiseVolume( context, fileName, slices, imageData ) );
                Get( volume )->createWithData( imageData, {} );
            }
            return volume;
        }

        void GenerateWorleyNoise( const char* fileName, const I32 width, const I32 height, const I32 slices )
        {
            Byte* worlNoiseArray = new Byte[slices * width * height * 4];
            memset( worlNoiseArray, 255, slices * width * height * 4u );

            for ( I32 i = 0; i < slices * width * height * 4; i += 4 )
            {
                const glm::vec3 pos = glm::vec3( to_F32( (i / 4) % width ) / to_F32( width ),
                                                 to_F32( ((i / 4) / height) % height ) / to_F32( height ),
                                                 to_F32( (i / 4) / (slices * slices) ) / to_F32( slices ) );
                const F32 cell0 = 1.f - Tileable3dNoise::WorleyNoise( pos, 2.f );
                const F32 cell1 = 1.f - Tileable3dNoise::WorleyNoise( pos, 4.f );
                const F32 cell2 = 1.f - Tileable3dNoise::WorleyNoise( pos, 8.f );
                const F32 cell3 = 1.f - Tileable3dNoise::WorleyNoise( pos, 16.f );

                const F32 cellFBM0 = cell0 * 0.5f + cell1 * 0.35f + cell2 * 0.15f;
                const F32 cellFBM1 = cell1 * 0.5f + cell2 * 0.35f + cell3 * 0.15f;
                const F32 cellFBM2 = cell2 * 0.75f + cell3 * 0.25f; // Another octave would reach the texel frequency and alias, so this channel uses two
                worlNoiseArray[i + 0] = to_byte( cellFBM0 * 255 );
                worlNoiseArray[i + 1] = to_byte( cellFBM1 * 255 );
                worlNoiseArray[i + 2] = to_byte( cellFBM2 * 255 );
            }
            stbi_write_bmp( fileName, width * slices, height, 4, worlNoiseArray );
            delete[] worlNoiseArray;
        }

        void GeneratePerlinWorleyNoise( PlatformContext& context, const char* fileName, const I32 width, const I32 height, const I32 slices )
        {
            constexpr bool s_parallelBuild = true;

            Byte* perlWorlNoiseArray = new Byte[slices * width * height * 4];

            const auto cbk = [width, height, slices, perlWorlNoiseArray](const U32 i)
            {
                const glm::vec3 pos = glm::vec3( to_F32( (i / 4) % width ) / to_F32( width ),
                                                 to_F32( ((i / 4) / height) % height ) / to_F32( height ),
                                                 to_F32( (i / 4) / (slices * slices) ) / to_F32( slices ) );
                // Perlin FBM noise
                const F32 perlinNoise = Tileable3dNoise::PerlinNoise( pos, 8, 3 );

                const F32 worleyNoise00 = (1.f - Tileable3dNoise::WorleyNoise( pos, 8 ));
                const F32 worleyNoise01 = (1.f - Tileable3dNoise::WorleyNoise( pos, 32 ));
                const F32 worleyNoise02 = (1.f - Tileable3dNoise::WorleyNoise( pos, 56 ));
                                                                                              // PerlinWorley noise as described p.101 of GPU Pro 7
                const F32 worleyFBM = worleyNoise00 * 0.625f + worleyNoise01 * 0.25f + worleyNoise02 * 0.125f;
                const F32 PerlWorlNoise = MAP( perlinNoise, 0.f, 1.f, worleyFBM, 1.f );

                const F32 worleyNoise12 = (1.f - Tileable3dNoise::WorleyNoise( pos, 16 ));
                const F32 worleyNoise14 = (1.f - Tileable3dNoise::WorleyNoise( pos, 64 ));
                // Three frequency of Worley FBM noise
                const F32 worleyFBM0 = worleyNoise00 * 0.625f + worleyNoise12 * 0.25f + worleyNoise01 * 0.125f;
                const F32 worleyFBM1 = worleyNoise12 * 0.625f + worleyNoise01 * 0.25f + worleyNoise14 * 0.125f;
                const F32 worleyFBM2 = worleyNoise01 * 0.750f + worleyNoise14 * 0.25f; // Another octave would reach the texel frequency and alias, so this channel uses two
                perlWorlNoiseArray[i + 0] = to_byte( PerlWorlNoise * 255 );
                perlWorlNoiseArray[i + 1] = to_byte( worleyFBM0 * 255 );
                perlWorlNoiseArray[i + 2] = to_byte( worleyFBM1 * 255 );
                perlWorlNoiseArray[i + 3] = to_byte( worleyFBM2 * 255 );
            };

            if constexpr ( s_parallelBuild )
            {
                ParallelForDescriptor descriptor = {};
                descriptor._iterCount = slices * width * height * 4u;
                descriptor._partitionSize = slices;
                Parallel_For( context.taskPool( TaskPoolType::HIGH_PRIORITY ), descriptor, [&]( const U32 start, const U32 end ) -> void
                {
                    for ( U32 i = start; i < end; i += 4 )
                    {
                        cbk(i);
                    }
                });
            }
            else
            {
                for ( U32 i = 0; i < to_U32( slices * width * height * 4u ); i += 4 )
                {
                    cbk(i);
                }
            }
        
            stbi_write_tga( fileName, width * slices, height, 4, perlWorlNoiseArray );
            delete[] perlWorlNoiseArray;
        }
    }


void Sky::OnStartup( PlatformContext& context )
{
    static bool init = false;
    if ( init )
    {
        return;
    }

    init = true;
    //ref: https://github.com/clayjohn/realtime_clouds/blob/master/gen_noise.cpp
    std::array<Task*, 3> tasks{ nullptr };

    const ResourcePath curlNoise = procLocation() / curlTexName;
    const ResourcePath weather = procLocation() / weatherTexName;
    const ResourcePath worlNoise = procLocation() / worlTexName;
    const ResourcePath perWordNoise = procLocation() / perlWorlTexName;

    if ( g_alwaysGenerateWeatherTextures || !fileExists( curlNoise ) )
    {
        Console::printfn( LOCALE_STR( "LOG_SKY_GENERATING_CURL_NOISE_128X128_RGB" ) );
        tasks[0] = CreateTask( [fileName = curlNoise.string()]( const Task& )
                               {
                                   GenerateCurlNoise( fileName.c_str(), 128, 128 );
                               } );
        context.taskPool(TaskPoolType::HIGH_PRIORITY).enqueue( *tasks[0] );
        Console::printfn( LOCALE_STR( "LOG_SKY_DONE" ) );
    }
    
    if ( g_alwaysGenerateWeatherTextures || !fileExists( weather ) )
    {
        Console::printfn( LOCALE_STR( "LOG_SKY_GENERATING_PERLIN_NOISE_LUT_S" ) );
        Console::printfn( LOCALE_STR( "LOG_SKY_GENERATING_WEATHER_NOISE_512X512_RGB" ) );
        tasks[1] = CreateTask( [fileName = weather.string()]( const Task& )
                               {
                                   GeneratePerlinNoise( fileName.c_str(), 512, 512 );
                               } );
        context.taskPool(TaskPoolType::HIGH_PRIORITY).enqueue( *tasks[1] );
        Console::printfn( LOCALE_STR( "LOG_SKY_DONE" ) );
    }

    if ( g_alwaysGenerateWeatherTextures || !fileExists( worlNoise ) )
    {
        //worley and perlin-worley are from github/sebh/TileableVolumeNoise
        //which is in turn based on noise described in 'real time rendering of volumetric cloudscapes for horizon zero dawn'
        Console::printfn( LOCALE_STR( "LOG_SKY_GENERATING_WORLEY_NOISE_X_X_RGB" ), worleySlices, worleySlices, worleySlices );
        tasks[2] = CreateTask( [fileName = worlNoise.string()]( const Task& )
                               {
                                   GenerateWorleyNoise( fileName.c_str(), worleySlices, worleySlices, worleySlices );
                               } );
        context.taskPool(TaskPoolType::HIGH_PRIORITY).enqueue( *tasks[2] );
        Console::printfn( LOCALE_STR( "LOG_SKY_DONE" ) );
    }

    if ( g_alwaysGenerateWeatherTextures || !fileExists( perWordNoise ) )
    {
        Console::printfn( LOCALE_STR( "LOG_SKY_GENERATING_PERLIN_WORLEY_NOISE_X_X" ), perlinWorleySlices, perlinWorleySlices, perlinWorleySlices);
        GeneratePerlinWorleyNoise( context, perWordNoise.string().c_str(), perlinWorleySlices, perlinWorleySlices, perlinWorleySlices );
        Console::printfn( LOCALE_STR( "LOG_SKY_DONE" ) );
    }

    bool keepWaiting = true;
    while ( keepWaiting )
    {
        keepWaiting = false;
        for ( Task* task : tasks )
        {
            if ( task != nullptr && !Finished( *task ) )
            {
                keepWaiting = true;
                break;
            }
        }
    }
}

Sky::Sky( const ResourceDescriptor<Sky>& descriptor )
    : SceneNode( descriptor,
                 GetSceneNodeType<Sky>(),
                 to_base( ComponentType::TRANSFORM ) | to_base( ComponentType::BOUNDS ) | to_base( ComponentType::SCRIPT ) )
    , _diameter( descriptor.ID() )
{
    nightSkyColour( { 0.05f, 0.06f, 0.1f, 1.f } );
    moonColour( { 1.1f, 1.f, 0.8f } );

    std::tm sunDate = MakeSunDateTime( SimpleDate{ Config::DayNight::DEFAULT_SUN_DAY, Config::DayNight::DEFAULT_SUN_MONTH }, SimpleTime{ 12u, 0u } );
    _sun.SetLocation( -2.589910f, 51.45414f ); // Bristol :D
    _sun.SetDate( sunDate );

    _renderState.addToDrawExclusionMask( RenderStage::SHADOW );
}

Sky::~Sky() = default;

bool Sky::load( PlatformContext& context )
{
    if ( _sky != INVALID_HANDLE<Sphere3D> )
    {
        return false;
    }

    std::atomic_uint loadTasks = 0u;
    bool skyboxWasInCache = false;

    _skyboxSampler._wrapU = TextureWrap::CLAMP_TO_EDGE;
    _skyboxSampler._wrapV = TextureWrap::CLAMP_TO_EDGE;
    _skyboxSampler._wrapW = TextureWrap::CLAMP_TO_EDGE;
    _skyboxSampler._minFilter = TextureFilter::LINEAR;
    _skyboxSampler._magFilter = TextureFilter::LINEAR;
    _skyboxSampler._mipSampling = TextureMipSampling::NONE;
    _skyboxSampler._anisotropyLevel = 0u;

    SamplerDescriptor& noiseSamplerMipMap = _cloudSampler;
    noiseSamplerMipMap._wrapU = TextureWrap::REPEAT;
    noiseSamplerMipMap._wrapV = TextureWrap::REPEAT;
    noiseSamplerMipMap._wrapW = TextureWrap::REPEAT;
    noiseSamplerMipMap._minFilter = TextureFilter::LINEAR;
    noiseSamplerMipMap._magFilter = TextureFilter::LINEAR;
    noiseSamplerMipMap._mipSampling = TextureMipSampling::LINEAR;
    noiseSamplerMipMap._anisotropyLevel = 8u;
    {
        TextureDescriptor textureDescriptor{};
        textureDescriptor._texType = TextureType::TEXTURE_3D;
        textureDescriptor._textureOptions._alphaChannelTransparency = false;
        textureDescriptor._textureOptions._outputFormat = ImageTools::ImageOutputFormat::UNCOMPRESSED;
        textureDescriptor._mipMappingState = MipMappingState::AUTO;

        ResourceDescriptor<Texture> perlWorlDescriptor( "perlWorl", textureDescriptor );
        perlWorlDescriptor.waitForReady( true );
        _perlWorlNoiseTex = CreateNoiseVolume( context, perlWorlDescriptor, perlWorlTexName, perlinWorleySlices );

        ResourceDescriptor<Texture> worlDescriptor( "worlNoise", textureDescriptor );
        worlDescriptor.waitForReady( true );
        _worlNoiseTex = CreateNoiseVolume( context, worlDescriptor, worlTexName, worleySlices );

        textureDescriptor._texType = TextureType::TEXTURE_2D_ARRAY;

        ResourceDescriptor<Texture> weatherDescriptor( "Weather", textureDescriptor );
        weatherDescriptor.assetName( weatherTexName );
        weatherDescriptor.assetLocation( procLocation() );
        weatherDescriptor.waitForReady( false );
        _weatherTex = CreateResource( weatherDescriptor );

        ResourceDescriptor<Texture> curlDescriptor( "CurlNoise", textureDescriptor );
        curlDescriptor.assetName( curlTexName );
        curlDescriptor.assetLocation( procLocation() );
        curlDescriptor.waitForReady( false );
        _curlNoiseTex = CreateResource( curlDescriptor );
    }
    {
        ResourceDescriptor<Texture> skyboxTextures( "SkyTextures" );
        skyboxTextures.assetName(
            "skyboxDay_FRONT.jpg, skyboxDay_BACK.jpg, skyboxDay_UP.jpg, skyboxDay_DOWN.jpg, skyboxDay_LEFT.jpg, skyboxDay_RIGHT.jpg," //Day
            "Milkyway_posx.jpg, Milkyway_negx.jpg, Milkyway_posy.jpg, Milkyway_negy.jpg, Milkyway_posz.jpg, Milkyway_negz.jpg"  //Night
        );
        skyboxTextures.assetLocation( Paths::g_imagesLocation / "skyboxes" );
        skyboxTextures.waitForReady( false );

        TextureDescriptor& skyboxTexture = skyboxTextures._propertyDescriptor;
        skyboxTexture._texType = TextureType::TEXTURE_CUBE_ARRAY;
        skyboxTexture._packing = GFXImagePacking::NORMALIZED_SRGB;
        skyboxTexture._textureOptions._alphaChannelTransparency = false;

        _skybox = CreateResource( skyboxTextures, skyboxWasInCache, loadTasks );
    }

    const F32 radius = _diameter * 0.5f;

    ResourceDescriptor<Sphere3D> skybox( "SkyBox" );
    skybox.flag( true );  // no default material;
    skybox.ID( 4 ); // resolution
    skybox.enumValue( Util::FLOAT_TO_UINT( radius ) ); // radius
    _sky = CreateResource( skybox );

    ResourcePtr<Sphere3D> skyPtr = Get(_sky);
    skyPtr->renderState().drawState( false );

    WAIT_FOR_CONDITION( loadTasks.load() == 0u );

    const ResourceState skyboxState = ResourceCache::Inspect( _skybox )._state;
    if ( skyboxState == ResourceState::RES_UNKNOWN || skyboxState == ResourceState::RES_THREAD_LOAD_FAILED || skyboxState == ResourceState::RES_LOAD_FAILED )
    {
        if ( skyboxWasInCache )
        {
            // A failed load releases only the reference of the sky that started it
            DestroyResource( _skybox );
        }
        // The shader needs a cube even if a picture is missing. The load has already reported that
        _skybox = GetResourceRef( Texture::DefaultTexture( TextureType::TEXTURE_CUBE_ARRAY, GFXDataFormat::UNSIGNED_BYTE, false ) );
    }

    ResourceDescriptor<Material> skyMaterial( "skyMaterial_" + resourceName() );
    Handle<Material> skyMat = CreateResource( skyMaterial );
    ResourcePtr<Material> skyMatPtr = Get(skyMat);

    const AttributeMap attributes = skyPtr->geometryBuffer()->generateAttributeMap();

    skyMatPtr->updatePriorirty( Material::UpdatePriority::High );
    skyMatPtr->properties().shadingMode( ShadingMode::PBR_MR );
    skyMatPtr->properties().roughness( 0.01f );
    skyMatPtr->setPipelineLayout( PrimitiveTopology::TRIANGLE_STRIP, attributes);
    skyMatPtr->computeRenderStateCBK( []( [[maybe_unused]] Material* material, [[maybe_unused]] const RenderStagePass stagePass, RenderStateBlock& blockInOut)
    {
        // The camera sits inside the sky dome
        blockInOut._cullMode = CullMode::FRONT;
        // The sky sits just in front of the far plane and writes depth only in its pre-pass, so its colour pass only needs
        // nothing nearer at the pixel. With EQUAL, part of the sky in Vulkan probe captures failed the test against its own
        // pre-pass depth and showed the probe clear colour. Why the depths differ there is not known.
        blockInOut._zFunc = ComparisonFunction::LEQUAL;
    });

    // Its shaders handle or ignore the material debug views themselves
    skyMatPtr->debugViewPrograms( false );
    skyMatPtr->computeShaderCBK( []( [[maybe_unused]] Material* material, const RenderStagePass stagePass )
    {
        ShaderModuleDescriptor vertModule = {};
        vertModule._moduleType = ShaderType::VERTEX;
        vertModule._sourceFile = "sky.glsl";

        ShaderModuleDescriptor fragModule = {};
        fragModule._moduleType = ShaderType::FRAGMENT;
        fragModule._sourceFile = "sky.glsl";

        ShaderProgramDescriptor shaderDescriptor = {};
        
        if ( IsDepthPass( stagePass ) )
        {
            vertModule._variant = "NoClouds";
            vertModule._defines.emplace_back("NO_ATMOSPHERE", true);

            shaderDescriptor._modules.push_back( vertModule );

            if ( stagePass._stage == RenderStage::DISPLAY )
            {
                fragModule._defines.emplace_back( "NO_ATMOSPHERE", true );
                fragModule._variant = "PrePass";
                shaderDescriptor._modules.push_back( fragModule );
                shaderDescriptor._name = "sky_PrePass";
            }
            else
            {
                shaderDescriptor._name = "sky_Depth";
            }
        }
        else
        {
            shaderDescriptor._name = "sky_Display";
            vertModule._variant = "Clouds";
            fragModule._variant = "Clouds";
            shaderDescriptor._modules.push_back( vertModule );
            shaderDescriptor._modules.push_back( fragModule );
        }

        shaderDescriptor._globalDefines.emplace_back( "SUN_ENERGY 1000.f" );
        shaderDescriptor._globalDefines.emplace_back( Util::StringFormat( "SUN_SIZE {}f", SUN_ANGULAR_DIAMETER_RAD ) );
        shaderDescriptor._globalDefines.emplace_back( "RAYLEIGH_SCALE 7994.f" );
        shaderDescriptor._globalDefines.emplace_back( "MIE_SCALE 1200.f" );
        shaderDescriptor._globalDefines.emplace_back( "RAYLEIGH_COEFF vec3(5.5f, 13.0f, 22.4f)" );
        shaderDescriptor._globalDefines.emplace_back( "MIE_COEFF vec3(21.0f)" );

        shaderDescriptor._globalDefines.emplace_back( "SKIP_REFLECT_REFRACT", true);
        shaderDescriptor._globalDefines.emplace_back( "dvd_NightSkyColour PushData0[0].rgb" );
        shaderDescriptor._globalDefines.emplace_back( "dvd_RaySteps PushData0[0].w" );
        shaderDescriptor._globalDefines.emplace_back( "dvd_MoonColour PushData0[1].rgb" );
        shaderDescriptor._globalDefines.emplace_back( "dvd_MoonScale (dvd_IsSkyLightCapture ? 0.f : PushData0[1].w)" );
        shaderDescriptor._globalDefines.emplace_back( "dvd_NightSkyLight PushData0[1].w" );
        shaderDescriptor._globalDefines.emplace_back( "dvd_UseDaySkybox ((int(PushData0[2].x) & 1) != 0)" );
        shaderDescriptor._globalDefines.emplace_back( "dvd_UseNightSkybox ((int(PushData0[2].x) & 2) != 0)" );
        shaderDescriptor._globalDefines.emplace_back( "dvd_IsSkyLightCapture ((int(PushData0[2].x) & 8) != 0)" );
        shaderDescriptor._globalDefines.emplace_back( "dvd_CloudOffset vec2(PushData0[2].y, PushData1[3].w)" );
        shaderDescriptor._globalDefines.emplace_back( "dvd_CloudShapeOffset PushData1[0].x" );
        shaderDescriptor._globalDefines.emplace_back( "dvd_CloudLayerMinMaxHeight PushData0[2].zw" );
        shaderDescriptor._globalDefines.emplace_back( "dvd_SunDiskSize PushData0[3].x" );
        shaderDescriptor._globalDefines.emplace_back( "dvd_PlanetRadius PushData0[3].y" );
        shaderDescriptor._globalDefines.emplace_back( "dvd_CloudDensity PushData0[3].z" );
        shaderDescriptor._globalDefines.emplace_back( "dvd_CloudCoverage PushData0[3].w" );
        shaderDescriptor._globalDefines.emplace_back( "dvd_EnableClouds ((int(PushData0[2].x) & 4) != 0)" );
        shaderDescriptor._globalDefines.emplace_back( "dvd_Exposure PushData1[0].y" );
        shaderDescriptor._globalDefines.emplace_back( "dvd_MieEccentricity PushData1[0].z" );
        shaderDescriptor._globalDefines.emplace_back( "dvd_Turbidity PushData1[0].w" );
        shaderDescriptor._globalDefines.emplace_back( "dvd_RayleighColour PushData1[1].rgb" );
        shaderDescriptor._globalDefines.emplace_back( "dvd_Rayleigh PushData1[1].w" );
        shaderDescriptor._globalDefines.emplace_back( "dvd_MieColour PushData1[2].rgb" );
        shaderDescriptor._globalDefines.emplace_back( "dvd_Mie PushData1[2].w" );
        shaderDescriptor._globalDefines.emplace_back( "dvd_GroundColour PushData1[3].rgb" );
        // The sky light capture never needs both
        shaderDescriptor._globalDefines.emplace_back( "dvd_GroundAlbedo PushData1[3].rgb" );

        return shaderDescriptor;
    });

    DIVIDE_EXPECTED_CALL( WaitForReady( Get(_weatherTex) ) );

    skyMatPtr->setTexture( TextureSlot::UNIT0, _skybox, _skyboxSampler, TextureOperation::NONE );
    skyMatPtr->setTexture( TextureSlot::HEIGHTMAP, _weatherTex, noiseSamplerMipMap, TextureOperation::NONE );
    skyMatPtr->setTexture( TextureSlot::UNIT1, _curlNoiseTex, noiseSamplerMipMap, TextureOperation::NONE );
    skyMatPtr->setTexture( TextureSlot::SPECULAR, _worlNoiseTex, noiseSamplerMipMap, TextureOperation::NONE );
    skyMatPtr->setTexture( TextureSlot::NORMALMAP, _perlWorlNoiseTex, noiseSamplerMipMap, TextureOperation::NONE );

    setMaterialTemplate( skyMat, attributes );

    setBounds( BoundingBox( float3( -radius ), float3( radius ) ) );

    // Without shadow mapping no shader reads the map
    if ( context.config().rendering.shadowMapping.enabled )
    {
        _cloudShadowMap = std::make_unique<CloudShadowMap>( context.gfx() );
    }

    Console::printfn( LOCALE_STR( "CREATE_SKY_RES_OK" ) );

    return SceneNode::load( context );
}

void Sky::setSkyShaderData( const RenderStagePass renderStagePass, PushConstantsStruct& constantsInOut )
{
    U16 targetRayCount = rayCount();
    if ( targetRayCount > 16u &&
         renderStagePass._stage != RenderStage::DISPLAY &&
         renderStagePass._stage != RenderStage::NODE_PREVIEW )
    {
        targetRayCount = std::max<U16>(targetRayCount / 4, 4u);
    }

    constantsInOut.data[0]._vec[0].set( nightSkyColour().rgb, to_F32( targetRayCount ) );
    const bool skyLight = SceneEnvironmentProbePool::IsSkyLightCapture( renderStagePass );
    // The moon's disc is the directional light's share, so the sky light leaves it out and uses its slot
    constantsInOut.data[0]._vec[1].set( moonColour().rgb, skyLight ? nightSkyLight() : moonScale() );
    const F32 skyFlags = (useDaySkybox() ? 1.f : 0.f) +
                         (useNightSkybox() ? 2.f : 0.f) +
                         (enableProceduralClouds() ? 4.f : 0.f) +
                         (skyLight ? 8.f : 0.f);
    constantsInOut.data[0]._vec[2].set( skyFlags, _cloudOffset.x, _atmosphere._cloudLayerMinMaxHeight.min, _atmosphere._cloudLayerMinMaxHeight.max );
    constantsInOut.data[0]._vec[3].set( _atmosphere._sunDiskSize, _atmosphere._planetRadius, _atmosphere._cloudDensity, _atmosphere._cloudCoverage );
    constantsInOut.data[1]._vec[0].set( _cloudShapeOffset, exposure(), _atmosphere._mieEccentricity, _atmosphere._turbidity );
    constantsInOut.data[1]._vec[1].set( _atmosphere._rayleighColour.r, _atmosphere._rayleighColour.g, _atmosphere._rayleighColour.b, _atmosphere._rayleigh );
    constantsInOut.data[1]._vec[2].set( _atmosphere._mieColour.r, _atmosphere._mieColour.g, _atmosphere._mieColour.b, _atmosphere._mie );
    const FColour4& ground = skyLight ? _groundAlbedo : _groundColour;
    constantsInOut.data[1]._vec[3].set( ground.r, ground.g, ground.b, _cloudOffset.y );
}

void Sky::postLoad( SceneGraphNode* sgn )
{
    DIVIDE_ASSERT( _sky != INVALID_HANDLE<Sphere3D> );

    SceneGraphNodeDescriptor skyNodeDescriptor;
    skyNodeDescriptor._serialize = false;
    skyNodeDescriptor._persistOnReset = true;
    skyNodeDescriptor._nodeHandle = FromSharedHandle( _sky );
    skyNodeDescriptor._name = sgn->name() + "_geometry";
    skyNodeDescriptor._usageContext = NodeUsageContext::NODE_STATIC;
    skyNodeDescriptor._componentMask = to_base( ComponentType::TRANSFORM ) |
                                       to_base( ComponentType::BOUNDS ) |
                                       to_base( ComponentType::RENDERING ) |
                                       to_base( ComponentType::NAVIGATION );
    sgn->addChildNode( skyNodeDescriptor )->get<BoundsComponent>()->collisionsEnabled(false);
    sgn->get<BoundsComponent>()->collisionsEnabled( false );

    RenderingComponent* renderable = sgn->get<RenderingComponent>();
    if ( renderable )
    {
        renderable->lockLoD( 0u );
        renderable->toggleRenderOption( RenderingComponent::RenderOptions::CAST_SHADOWS, false );
        renderable->occlusionCull(false);
    }

    _defaultAtmosphere = atmosphere();

    registerEditorFields( sgn->context() );

    SceneNode::postLoad( sgn );
}

void Sky::onEditorFieldsLoaded()
{
    _defaultAtmosphere = atmosphere();
    _atmosphereChanged = true;
    rebuildDrawCommands( true );
}

void Sky::registerEditorFields( PlatformContext& context )
{
    registerEditorComponent( context );
    DIVIDE_ASSERT( _editorComponent != nullptr );

    _editorComponent->onChangedCbk( [this]( const std::string_view field )
                                       {
                                           if ( field == "Reset To Scene Default" )
                                           {
                                               _atmosphere = defaultAtmosphere();
                                           }
                                           else if ( field == "Reset To Global Default" )
                                           {
                                               _atmosphere = initialAtmosphere();
                                           }
                                           else if ( field == "Enable Procedural Clouds" )
                                           {
                                               rebuildDrawCommands( true );
                                           }
                                           else if ( field == "Update Sky Light" || field == "Ground Albedo" || field == "Night Sky Light" )
                                           {
                                               SceneEnvironmentProbePool::SkyLightNeedsRefresh( true );
                                           }

                                           _atmosphereChanged = true;
                                       } );

    {
        EditorComponentField separatorField = {};
        separatorField._name = "Sun/Sky";
        separatorField._type = EditorComponentFieldType::SEPARATOR;
        _editorComponent->registerField( MOV( separatorField ) );

        EditorComponentField rayCountField = {};
        rayCountField._name = "Cloud Ray Count";
        rayCountField._tooltip = "Base number of rays used for cloud marching";
        rayCountField._data = &_rayCount;
        rayCountField._type = EditorComponentFieldType::SLIDER_TYPE;
        rayCountField._resetValue = 128.f;
        rayCountField._readOnly = false;
        rayCountField._range = { 32.f, 512.f };
        rayCountField._basicType = PushConstantType::UINT;
        rayCountField._basicTypeSize = PushConstantSize::WORD;
        _editorComponent->registerField( MOV( rayCountField ) );

        EditorComponentField sunIntensityField = {};
        sunIntensityField._name = "Sun Disk Size";
        sunIntensityField._tooltip = "(0.01x - 15.0x) - visual size of the sun disc.";
        sunIntensityField._data = &_atmosphere._sunDiskSize;
        sunIntensityField._type = EditorComponentFieldType::SLIDER_TYPE;
        sunIntensityField._resetValue = 1.f;
        sunIntensityField._readOnly = false;
        sunIntensityField._range = { 0.01f, 15.0f };
        sunIntensityField._basicType = PushConstantType::FLOAT;
        _editorComponent->registerField( MOV( sunIntensityField ) );

        EditorComponentField skyLuminanceField = {};
        skyLuminanceField._name = "Exposure";
        skyLuminanceField._tooltip = "(0.01 - 128.f) - Tone mapping luminance value.";
        skyLuminanceField._data = &_exposure;
        skyLuminanceField._type = EditorComponentFieldType::SLIDER_TYPE;
        skyLuminanceField._readOnly = false;
        skyLuminanceField._range = { 0.01f, 128.f };
        skyLuminanceField._basicType = PushConstantType::FLOAT;
        _editorComponent->registerField( MOV( skyLuminanceField ) );
    }
    {
        EditorComponentField separatorField = {};
        separatorField._name = "Atmosphere";
        separatorField._type = EditorComponentFieldType::SEPARATOR;
        _editorComponent->registerField( MOV( separatorField ) );

        EditorComponentField planetRadiusField = {};
        planetRadiusField._name = "Planet Radius (m)";
        planetRadiusField._tooltip = "The radius of the Earth (default: 6371e3m, range: [2000e3m...9000e3m])";
        planetRadiusField._data = &_atmosphere._planetRadius;
        planetRadiusField._type = EditorComponentFieldType::PUSH_TYPE;
        planetRadiusField._resetValue = 6'371'000.f;
        planetRadiusField._readOnly = false;
        planetRadiusField._range = { 2'000'000.f, 9'000'000.f };
        planetRadiusField._basicType = PushConstantType::FLOAT;
        _editorComponent->registerField( MOV( planetRadiusField ) );

        EditorComponentField cloudHeightOffsetField = {};
        cloudHeightOffsetField._name = "Cloud height range (m)";
        cloudHeightOffsetField._tooltip = "Cloud layer will be limited to the range [cloudRadius + x, cloudRadius + y].";
        cloudHeightOffsetField._data = &_atmosphere._cloudLayerMinMaxHeight;
        cloudHeightOffsetField._type = EditorComponentFieldType::PUSH_TYPE;
        cloudHeightOffsetField._readOnly = false;
        cloudHeightOffsetField._range = { 10.f, 50000.f };
        cloudHeightOffsetField._basicType = PushConstantType::VEC2;
        _editorComponent->registerField( MOV( cloudHeightOffsetField ) );

        EditorComponentField rayleighColourField = {};
        rayleighColourField._name = "Rayleigh Colour";
        rayleighColourField._data = &_atmosphere._rayleighColour;
        rayleighColourField._type = EditorComponentFieldType::PUSH_TYPE;
        rayleighColourField._readOnly = false;
        rayleighColourField._basicType = PushConstantType::FCOLOUR3;
        _editorComponent->registerField( MOV( rayleighColourField ) );

        EditorComponentField rayleighField = {};
        rayleighField._name = "Rayleigh Factor";
        rayleighField._data = &_atmosphere._rayleigh;
        rayleighField._type = EditorComponentFieldType::SLIDER_TYPE;
        rayleighField._resetValue = initialAtmosphere()._rayleigh;
        rayleighField._readOnly = false;
        rayleighField._range = { 0.f, 64.0f };
        rayleighField._basicType = PushConstantType::FLOAT;
        _editorComponent->registerField( MOV( rayleighField ) );

        EditorComponentField mieColourField = {};
        mieColourField._name = "Mie Colour";
        mieColourField._data = &_atmosphere._mieColour;
        mieColourField._type = EditorComponentFieldType::PUSH_TYPE;
        mieColourField._readOnly = false;
        mieColourField._basicType = PushConstantType::FCOLOUR3;
        _editorComponent->registerField( MOV( mieColourField ) );

        EditorComponentField mieField = {};
        mieField._name = "Mie Factor";
        mieField._data = &_atmosphere._mie;
        mieField._type = EditorComponentFieldType::SLIDER_TYPE;
        mieField._resetValue = initialAtmosphere()._mie;
        mieField._readOnly = false;
        mieField._range = { 0.f, 64.0f };
        mieField._basicType = PushConstantType::FLOAT;
        _editorComponent->registerField( MOV( mieField ) );

        EditorComponentField mieEccentricityField = {};
        mieEccentricityField._name = "Mie Eccentricity Factor";
        mieEccentricityField._data = &_atmosphere._mieEccentricity;
        mieEccentricityField._type = EditorComponentFieldType::SLIDER_TYPE;
        mieEccentricityField._resetValue = initialAtmosphere()._mieEccentricity;
        mieEccentricityField._readOnly = false;
        mieEccentricityField._range = { -1.f, 1.f };
        mieEccentricityField._basicType = PushConstantType::FLOAT;
        _editorComponent->registerField( MOV( mieEccentricityField ) );

        EditorComponentField turbidityField = {};
        turbidityField._name = "Turbidity Factor";
        turbidityField._data = &_atmosphere._turbidity;
        turbidityField._type = EditorComponentFieldType::SLIDER_TYPE;
        turbidityField._resetValue = initialAtmosphere()._turbidity;
        turbidityField._readOnly = false;
        turbidityField._range = { 0.f, 1000.f };
        turbidityField._basicType = PushConstantType::FLOAT;
        _editorComponent->registerField( MOV( turbidityField ) );
    }
    {
        EditorComponentField separatorField = {};
        separatorField._name = "Weather";
        separatorField._type = EditorComponentFieldType::SEPARATOR;
        _editorComponent->registerField( MOV( separatorField ) );

        EditorComponentField cloudCoverageField = {};
        cloudCoverageField._name = "Cloud Coverage";
        cloudCoverageField._data = &_atmosphere._cloudCoverage;
        cloudCoverageField._type = EditorComponentFieldType::SLIDER_TYPE;
        cloudCoverageField._resetValue = initialAtmosphere()._cloudCoverage;
        cloudCoverageField._readOnly = false;
        cloudCoverageField._range = { 0.001f, 1.f };
        cloudCoverageField._basicType = PushConstantType::FLOAT;
        _editorComponent->registerField( MOV( cloudCoverageField ) );

        EditorComponentField cloudDensityField = {};
        cloudDensityField._name = "Cloud Density";
        cloudDensityField._data = &_atmosphere._cloudDensity;
        cloudDensityField._type = EditorComponentFieldType::SLIDER_TYPE;
        cloudDensityField._resetValue = initialAtmosphere()._cloudDensity;
        cloudDensityField._readOnly = false;
        cloudDensityField._range = { 0.001f, 1.f };
        cloudDensityField._basicType = PushConstantType::FLOAT;
        _editorComponent->registerField( MOV( cloudDensityField ) );

        EditorComponentField cloudWindSpeedField = {};
        cloudWindSpeedField._name = "Cloud Wind Speed";
        cloudWindSpeedField._tooltip = "Metres per second the clouds travel for each unit of scene wind speed.";
        cloudWindSpeedField._data = &_atmosphere._cloudWindSpeed;
        cloudWindSpeedField._type = EditorComponentFieldType::SLIDER_TYPE;
        cloudWindSpeedField._resetValue = Config::Sky::DEFAULT_CLOUD_WIND_SPEED;
        cloudWindSpeedField._readOnly = false;
        cloudWindSpeedField._range = { 0.f, 200.f };
        cloudWindSpeedField._basicType = PushConstantType::FLOAT;
        _editorComponent->registerField( MOV( cloudWindSpeedField ) );

        EditorComponentField cloudShapeSpeedField = {};
        cloudShapeSpeedField._name = "Cloud Shape Speed";
        cloudShapeSpeedField._tooltip = "How fast the clouds change shape, in metres per second their noise rises through them. 0 keeps their shape.";
        cloudShapeSpeedField._data = &_atmosphere._cloudShapeSpeed;
        cloudShapeSpeedField._type = EditorComponentFieldType::SLIDER_TYPE;
        cloudShapeSpeedField._resetValue = Config::Sky::DEFAULT_CLOUD_SHAPE_SPEED;
        cloudShapeSpeedField._readOnly = false;
        cloudShapeSpeedField._range = { 0.f, 100.f };
        cloudShapeSpeedField._basicType = PushConstantType::FLOAT;
        _editorComponent->registerField( MOV( cloudShapeSpeedField ) );

        EditorComponentField cloudShadowStrengthField = {};
        cloudShadowStrengthField._name = "Cloud Shadow Strength";
        cloudShadowStrengthField._tooltip = "How dark the shadows of the procedural clouds are. 0 turns them off.";
        cloudShadowStrengthField._data = &_atmosphere._cloudShadowStrength;
        cloudShadowStrengthField._type = EditorComponentFieldType::SLIDER_TYPE;
        cloudShadowStrengthField._resetValue = Config::Sky::DEFAULT_CLOUD_SHADOW_STRENGTH;
        cloudShadowStrengthField._readOnly = false;
        cloudShadowStrengthField._range = { 0.f, 1.f };
        cloudShadowStrengthField._basicType = PushConstantType::FLOAT;
        _editorComponent->registerField( MOV( cloudShadowStrengthField ) );
    }
    {
        EditorComponentField separator3Field = {};
        separator3Field._name = "Skybox";
        separator3Field._type = EditorComponentFieldType::SEPARATOR;
        _editorComponent->registerField( MOV( separator3Field ) );

        EditorComponentField useDaySkyboxField = {};
        useDaySkyboxField._name = "Use Day Skybox";
        useDaySkyboxField._data = &_useDaySkybox;
        useDaySkyboxField._type = EditorComponentFieldType::PUSH_TYPE;
        useDaySkyboxField._readOnly = false;
        useDaySkyboxField._basicType = PushConstantType::BOOL;
        _editorComponent->registerField( MOV( useDaySkyboxField ) );

        EditorComponentField useNightSkyboxField = {};
        useNightSkyboxField._name = "Use Night Skybox";
        useNightSkyboxField._data = &_useNightSkybox;
        useNightSkyboxField._type = EditorComponentFieldType::PUSH_TYPE;
        useNightSkyboxField._readOnly = false;
        useNightSkyboxField._basicType = PushConstantType::BOOL;
        _editorComponent->registerField( MOV( useNightSkyboxField ) );

        EditorComponentField useProceduralCloudsField = {};
        useProceduralCloudsField._name = "Enable Procedural Clouds";
        useProceduralCloudsField._data = &_enableProceduralClouds;
        useProceduralCloudsField._type = EditorComponentFieldType::PUSH_TYPE;
        useProceduralCloudsField._readOnly = false;
        useProceduralCloudsField._basicType = PushConstantType::BOOL;
        _editorComponent->registerField( MOV( useProceduralCloudsField ) );

        EditorComponentField groundColourField = {};
        groundColourField._name = "Ground Colour";
        groundColourField._tooltip = LOCALE_TEXT( "EDITOR_SKY_GROUND_COLOUR_TIP" );
        groundColourField._data = &_groundColour;
        groundColourField._type = EditorComponentFieldType::PUSH_TYPE;
        groundColourField._readOnly = false;
        groundColourField._basicType = PushConstantType::FCOLOUR4;
        _editorComponent->registerField( MOV( groundColourField ) );

        EditorComponentField groundAlbedoField = {};
        groundAlbedoField._name = "Ground Albedo";
        groundAlbedoField._tooltip = LOCALE_TEXT( "EDITOR_SKY_GROUND_ALBEDO_TIP" );
        groundAlbedoField._data = &_groundAlbedo;
        groundAlbedoField._type = EditorComponentFieldType::PUSH_TYPE;
        groundAlbedoField._readOnly = false;
        groundAlbedoField._basicType = PushConstantType::FCOLOUR4;
        _editorComponent->registerField( MOV( groundAlbedoField ) );

        EditorComponentField nightSkyLightField = {};
        nightSkyLightField._name = "Night Sky Light";
        nightSkyLightField._tooltip = "How strongly the night sky lights the scene. 1 is what the visible sky gives; more shows shapes in the shade without changing the sky itself.";
        nightSkyLightField._data = &_nightSkyLight;
        nightSkyLightField._type = EditorComponentFieldType::SLIDER_TYPE;
        nightSkyLightField._resetValue = 1.f;
        nightSkyLightField._readOnly = false;
        nightSkyLightField._range = { 0.f, 20.f };
        nightSkyLightField._basicType = PushConstantType::FLOAT;
        _editorComponent->registerField( MOV( nightSkyLightField ) );

        EditorComponentField nightColourField = {};
        nightColourField._name = "Night Colour";
        nightColourField._data = &_nightSkyColour;
        nightColourField._type = EditorComponentFieldType::PUSH_TYPE;
        nightColourField._readOnly = false;
        nightColourField._basicType = PushConstantType::FCOLOUR4;
        _editorComponent->registerField( MOV( nightColourField ) );

        EditorComponentField moonColourField = {};
        moonColourField._name = "Moon Colour";
        moonColourField._data = &_moonColour;
        moonColourField._type = EditorComponentFieldType::PUSH_TYPE;
        moonColourField._readOnly = false;
        moonColourField._basicType = PushConstantType::FCOLOUR4;
        _editorComponent->registerField( MOV( moonColourField ) );

        EditorComponentField moonScaleField = {};
        moonScaleField._name = "Moon Scale";
        moonScaleField._tooltip = "0.15 matches the view from Earth (0.518 degrees). The default 0.5 enlarges the Moon to show surface detail (1.73 degrees).";
        moonScaleField._data = &_moonScale;
        moonScaleField._type = EditorComponentFieldType::PUSH_TYPE;
        moonScaleField._readOnly = false;
        moonScaleField._range = { 0.001f, 0.99f };
        moonScaleField._basicType = PushConstantType::FLOAT;
        _editorComponent->registerField( MOV( moonScaleField ) );

        EditorComponentField moonlightIntensityField = {};
        moonlightIntensityField._name = "Moonlight Intensity";
        moonlightIntensityField._tooltip = "How strongly the full moon lights the scene, as a share of the sun light's intensity. 0 turns moonlight and its shadows off.";
        moonlightIntensityField._data = &_moonlightIntensity;
        moonlightIntensityField._type = EditorComponentFieldType::SLIDER_TYPE;
        moonlightIntensityField._resetValue = Config::DayNight::DEFAULT_MOONLIGHT_INTENSITY;
        moonlightIntensityField._readOnly = false;
        moonlightIntensityField._range = { 0.f, 1.f };
        moonlightIntensityField._basicType = PushConstantType::FLOAT;
        _editorComponent->registerField( MOV( moonlightIntensityField ) );

        EditorComponentField moonlightColourField = {};
        moonlightColourField._name = "Moonlight Colour";
        moonlightColourField._tooltip = "Tint of the light the moon casts on the scene. Multiplied by the Moon Colour.";
        moonlightColourField._data = &_moonlightColour;
        moonlightColourField._type = EditorComponentFieldType::PUSH_TYPE;
        moonlightColourField._readOnly = false;
        moonlightColourField._basicType = PushConstantType::FCOLOUR4;
        _editorComponent->registerField( MOV( moonlightColourField ) );
    }
    {
        EditorComponentField separatorField = {};
        separatorField._name = "Reset";
        separatorField._type = EditorComponentFieldType::SEPARATOR;
        _editorComponent->registerField( MOV( separatorField ) );

        EditorComponentField resetSceneField = {};
        resetSceneField._name = "Reset To Scene Default";
        resetSceneField._tooltip = "Default = whatever value was set at load time for this scene.";
        resetSceneField._type = EditorComponentFieldType::BUTTON;
        _editorComponent->registerField( MOV( resetSceneField ) );

        EditorComponentField resetGlobalField = {};
        resetGlobalField._name = "Reset To Global Default";
        resetGlobalField._tooltip = "Default = whatever value was encoded into the engine.";
        resetGlobalField._type = EditorComponentFieldType::BUTTON;
        _editorComponent->registerField( MOV( resetGlobalField ) );

        EditorComponentField rebuildSkyLightField = {};
        rebuildSkyLightField._name = "Update Sky Light";
        rebuildSkyLightField._tooltip = "Rebuild the sky light data (refresh sky probe)";
        rebuildSkyLightField._type = EditorComponentFieldType::BUTTON;
        _editorComponent->registerField( MOV( rebuildSkyLightField ) );
    }
}

bool Sky::postLoad()
{
    return SceneNode::postLoad();
}

bool Sky::unload()
{
    _cloudShadowMap.reset();
    DestroyResource(_sky);
    return SceneNode::unload();
}

const SunInfo& Sky::setDateTime( struct tm* dateTime ) noexcept
{
    _sun.SetDate( *dateTime );
    return getCurrentDetails();
}

const SunInfo& Sky::setGeographicLocation( const SimpleLocation location ) noexcept
{
    _sun.SetLocation( location._longitude, location._latitude );
    return getCurrentDetails();
}

const SunInfo& Sky::setDateTimeAndLocation( struct tm* dateTime, SimpleLocation location, const D64 secondsAfter ) noexcept
{
    _sun.SetLocation( location._longitude, location._latitude );
    _sun.SetDate( *dateTime, secondsAfter );
    return getCurrentDetails();
}

const SunInfo& Sky::getCurrentDetails() const
{
    return _sun.GetDetails();
}

[[nodiscard]] float3 Sky::getSunPosition( const F32 radius ) const
{
    return _sun.GetSunPosition( radius );
}

[[nodiscard]] float3 Sky::getSunDirection( const F32 radius) const
{
    return Normalized(getSunPosition(radius));
}

bool Sky::isDay() const
{
    return getCurrentDetails().altitude > 0.f;
}

SimpleTime Sky::GetTimeOfDay() const noexcept
{
    return _sun.GetTimeOfDay();
}

SimpleLocation Sky::GetGeographicLocation() const noexcept
{
    return _sun.GetGeographicLocation();
}

float2 AdvanceCloudOffset( const float2 offset, const float2 windDirectionXZ, const F32 windSpeed, const F32 cloudWindSpeed, const F32 deltaSeconds ) noexcept
{
    const F32 directionLength = windDirectionXZ.length();
    const F32 distance = windSpeed * cloudWindSpeed * deltaSeconds;
    if ( directionLength <= EPSILON_F32 || !std::isfinite( directionLength ) || !std::isfinite( distance ) )
    {
        return offset;
    }

    const float2 moved = offset + windDirectionXZ * (distance / directionLength);
    return { std::fmod( moved.x, Config::Sky::CLOUD_PATTERN_PERIOD_METRES ), std::fmod( moved.y, Config::Sky::CLOUD_PATTERN_PERIOD_METRES ) };
}

F32 AdvanceCloudShape( const F32 offset, const F32 shapeSpeed, const F32 deltaSeconds ) noexcept
{
    const F32 distance = shapeSpeed * deltaSeconds;
    return std::isfinite( distance ) ? std::fmod( offset + distance, Config::Sky::CLOUD_PATTERN_PERIOD_METRES ) : offset;
}

void Sky::setAtmosphere( const Atmosphere& atmosphere )
{
    _atmosphere = atmosphere;
    _atmosphereChanged = true;
}

void Sky::setCloudClock( const std::optional<D64> seconds ) noexcept
{
    if ( !seconds.has_value() )
    {
        _cloudClock = {};
    }
    else if ( !_cloudSeconds.has_value() || std::abs( *seconds - *_cloudSeconds ) > Config::DayNight::CLOCK_JUMP_SECONDS )
    {
        redrawCloudShadows();
    }
    _cloudSeconds = seconds;
}

void Sky::redrawCloudShadows() noexcept
{
    ++_cloudJumps;
}

Handle<Texture> Sky::activeSkyBox() const noexcept
{
    return _skybox;
}

F32 Sky::cloudShadowStrength( const Light* light ) const noexcept
{
    return _enableProceduralClouds && light != nullptr ? CloudShadowStrength( _atmosphere._cloudShadowStrength, -light->directionCache().y ) : 0.f;
}

float4 Sky::cloudShadowDetails( const Light* light ) const noexcept
{
    const bool ready = _cloudShadowMap != nullptr && _cloudShadowMap->ready();
    return { _cloudOffset.x, _cloudOffset.y, _atmosphere._cloudLayerMinMaxHeight.min, ready ? cloudShadowStrength( light ) : 0.f };
}

void Sky::PrepareCloudShadows( Sky* sky, const Light* light, const U64 sceneTimeUS, GFX::CommandBuffer& bufferInOut )
{
    CloudShadowMap* const map = sky != nullptr ? sky->_cloudShadowMap.get() : nullptr;
    if ( map != nullptr && sky->cloudShadowStrength( light ) > 0.f )
    {
        const ResourcePtr<Texture> curl = Get( sky->_curlNoiseTex );
        const Atmosphere& atmosphere = sky->_atmosphere;
        // The other textures are loaded before the sky is
        if ( curl != nullptr && curl->getState() == ResourceState::RES_LOADED )
        {
            const CloudShadowKey key
            {
                ._directionToLight = -light->directionCache(),
                ._layerHeights   = atmosphere._cloudLayerMinMaxHeight,
                ._planetRadius   = atmosphere._planetRadius,
                ._coverage       = atmosphere._cloudCoverage,
                ._density        = atmosphere._cloudDensity,
                ._shapeOffset    = sky->_cloudShapeOffset,
                ._jumps          = sky->_cloudJumps
            };
            const CloudTextures textures
            {
                ._shape   = sky->_perlWorlNoiseTex,
                ._weather = sky->_weatherTex,
                ._detail  = sky->_worlNoiseTex,
                ._curl    = sky->_curlNoiseTex,
                ._sampler = sky->_cloudSampler
            };
            map->update( key, sceneTimeUS, textures, bufferInOut );
        }
    }
    CloudShadowMap::Bind( map, bufferInOut );
}

void Sky::sceneUpdate( const U64 deltaTimeUS, SceneGraphNode* sgn, SceneState& sceneState )
{
    if ( _atmosphereChanged )
    {
        if ( _atmosphere._cloudLayerMinMaxHeight < 1.f )
        {
            _atmosphere._cloudLayerMinMaxHeight = 1.f;
        }
        if ( _atmosphere._cloudLayerMinMaxHeight.min > _atmosphere._cloudLayerMinMaxHeight.max )
        {
            std::swap( _atmosphere._cloudLayerMinMaxHeight.min, _atmosphere._cloudLayerMinMaxHeight.max );
        }
        _atmosphereChanged = false;
    }

    const float2 windDirection{ sceneState.windDirX(), sceneState.windDirZ() };
    if ( _cloudSeconds.has_value() )
    {
        const float2 travelPerSecond = AdvanceCloudOffset( VECTOR2_ZERO,
                                                           windDirection,
                                                           sceneState.windSpeed(),
                                                           _atmosphere._cloudWindSpeed,
                                                           1.f );
        const F32 shapePerSecond = AdvanceCloudShape( 0.f, _atmosphere._cloudShapeSpeed, 1.f );
        const float3 velocity{ travelPerSecond.x, shapePerSecond, travelPerSecond.y };
        const float3 offset = _cloudClock.update( *_cloudSeconds, velocity );

        _cloudOffset      = offset.xz();
        _cloudShapeOffset = offset.y;
    }
    else
    {
        const F32 deltaSeconds = Time::MicrosecondsToSeconds<F32>( deltaTimeUS );
        _cloudOffset = AdvanceCloudOffset( _cloudOffset,
                                           windDirection,
                                           sceneState.windSpeed(),
                                           _atmosphere._cloudWindSpeed,
                                           deltaSeconds );
        _cloudShapeOffset = AdvanceCloudShape( _cloudShapeOffset, _atmosphere._cloudShapeSpeed, deltaSeconds );
    }

    SceneNode::sceneUpdate( deltaTimeUS, sgn, sceneState );
}

void Sky::enableProceduralClouds( const bool val )
{
    _enableProceduralClouds = val;
    _atmosphereChanged = true;
}

void Sky::useDaySkybox( const bool val )
{
    _useDaySkybox = val;
    _atmosphereChanged = true;
}

void Sky::useNightSkybox( const bool val )
{
    _useNightSkybox = val;
    _atmosphereChanged = true;
}

void Sky::moonlightIntensity( const F32 val )
{
    _moonlightIntensity = std::max( val, 0.f );
}

void Sky::nightSkyLight( const F32 val )
{
    _nightSkyLight = std::max( val, 0.f );
    SceneEnvironmentProbePool::SkyLightNeedsRefresh( true );
}

void Sky::moonScale( const F32 val )
{
    _moonScale = val;
    _atmosphereChanged = true;
}

void Sky::rayCount( const U16 val )
{
    _rayCount = CLAMPED<U16>(val, 32u, 512u);
    _atmosphereChanged = true;
}

void Sky::exposure( const F32 val )
{
    _exposure = CLAMPED(val, 0.01f, 128.0f);
    _atmosphereChanged = true;
}

void Sky::moonColour( const FColour4 val )
{
    _moonColour = val;
    _atmosphereChanged = true;
}

void Sky::nightSkyColour( const FColour4 val )
{
    _nightSkyColour = val;
    _atmosphereChanged = true;
}

void Sky::prepareRender( SceneGraphNode* sgn,
                         RenderingComponent& rComp,
                         RenderPackage& pkg,
                         GFX::MemoryBarrierCommand& postDrawMemCmd,
                         const RenderStagePass renderStagePass,
                         const CameraSnapshot& cameraSnapshot,
                         const bool refreshData )
{

    setSkyShaderData( renderStagePass, pkg.pushConstantsCmd()._fastData );

    VertexBuffer* skyBuffer = Get(_sky)->geometryBuffer();
    skyBuffer->commitData(postDrawMemCmd);
    rComp.setIndexBufferElementOffset(skyBuffer->firstIndexOffsetCount());
    SceneNode::prepareRender( sgn, rComp, pkg, postDrawMemCmd, renderStagePass, cameraSnapshot, refreshData );
}

void Sky::buildDrawCommands( SceneGraphNode* sgn, GenericDrawCommandContainer& cmdsOut )
{
    const VertexBuffer* skyBuffer = Get(_sky)->geometryBuffer();

    GenericDrawCommand& cmd = cmdsOut.emplace_back();
    toggleOption(cmd, CmdRenderOptions::RENDER_INDIRECT);
    cmd._sourceBuffers = skyBuffer->handles().data();
    cmd._sourceBuffersCount = skyBuffer->handles().size();
    cmd._cmd.indexCount = to_U32( skyBuffer->getIndexCount() );

    SceneEnvironmentProbePool::SkyLightNeedsRefresh( true );
    _atmosphereChanged = true;

    SceneNode::buildDrawCommands( sgn, cmdsOut );
}

}
