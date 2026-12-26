// Copyright (c) 2026 DIVIDE-Studio
#include "UnitTests/unitTestCommon.h"
#include "Platform/File/Headers/FileManagement.h"

#include "Core/Headers/Configuration.h"
#include "Platform/Video/Textures/Headers/SamplerDescriptor.h"
#include "Rendering/Camera/Headers/Camera.h"
#include "Rendering/PostFX/Headers/ScreenSpaceShadowSettings.h"
#include "Rendering/PostFX/Headers/ToneMapSettings.h"
#include "Utility/Headers/XMLNode.h"
#include "Utility/Headers/XMLParser.h"

namespace Divide
{
    namespace
    {
        struct SerializerCoverage
        {
            std::string_view _serializer;
            std::string_view _evidence;
        };

        // Serializers that forward to another serializer, or that are helpers of a pair, map to the test of
        // the code they reach.
        constexpr SerializerCoverage RoundTripTests[]
        {
            { "Camera::loadFromXML", "Camera state survives an XML round trip" },
            { "Camera::saveToXML", "Camera state survives an XML round trip" },
            { "Configuration::loadSettings", "Personal settings override individual shared values and recover from backup" },
            { "DecalDefinitionAsset::LoadDefinitionXML", "Decal definitions round-trip every field through XML" },
            { "DecalDefinitionAsset::SaveDefinitionXML", "Decal definitions round-trip every field through XML" },
            { "EditorComponent::loadFieldFromXML", "Matrix and vector fields round-trip through XML element by element" },
            { "EditorComponent::loadFromXML", "Typed dropdown fields preserve automatic and explicit values through XML and undo" },
            { "EditorComponent::saveFieldToXML", "Matrix and vector fields round-trip through XML element by element" },
            { "EditorComponent::saveToXML", "Typed dropdown fields preserve automatic and explicit values through XML and undo" },
            { "GrassCameraPushSettings::loadFromXML", "Grass camera push settings round-trip and reject invalid values" },
            { "GrassCameraPushSettings::saveToXML", "Grass camera push settings round-trip and reject invalid values" },
            { "Material::Properties::loadFromXML", "Alpha-tested material state survives XML round trips" },
            { "Material::Properties::saveToXML", "Alpha-tested material state survives XML round trips" },
            { "Material::loadFromXML", "Material render states round-trip through indexed State elements" },
            { "Material::loadRenderStatesFromXML", "Material render states round-trip through indexed State elements" },
            { "Material::saveRenderStatesToXML", "Material render states round-trip through indexed State elements" },
            { "Material::saveToXML", "Material render states round-trip through indexed State elements" },
            { "ParticleEmitter::loadFromXML", "Particle authoring accepts empty XML and round-trips versioned settings" },
            { "ParticleEmitter::saveToXML", "Particle authoring accepts empty XML and round-trips versioned settings" },
            { "ParticleEmitterSettings::LoadParticleEmitterSettings", "Particle authoring accepts empty XML and round-trips versioned settings" },
            { "ParticleEmitterSettings::SaveParticleEmitterSettings", "Particle authoring accepts empty XML and round-trips versioned settings" },
            { "PhysicsSceneSettings::LoadPhysicsSceneSettings", "Scene physics settings survive a save and load" },
            { "PhysicsSceneSettings::SavePhysicsSceneSettings", "Scene physics settings survive a save and load" },
            { "RenderStateBlock::LoadFromXML", "Render state block stencil state round-trips through XML" },
            { "RenderStateBlock::SaveToXML", "Render state block stencil state round-trips through XML" },
            { "SamplerDescriptor::loadFromXML", "Sampler descriptors survive an XML round trip" },
            { "SamplerDescriptor::saveToXML", "Sampler descriptors survive an XML round trip" },
            { "ScreenSpaceShadowSettings::LoadSceneScreenSpaceShadowSettings", "Scene screen-space shadow overrides round-trip and fall back to global settings" },
            { "ScreenSpaceShadowSettings::SaveSceneScreenSpaceShadowSettings", "Scene screen-space shadow overrides round-trip and fall back to global settings" },
            { "SceneNode::loadEditorFieldsFromXML", "Sky XML saved by the editor loads back unchanged" },
            { "SceneNode::loadFromXML", "Water settings load from XML before graph insertion" },
            { "SceneNode::saveToXML", "Water settings load from XML before graph insertion" },
            { "Terrain::loadFromXML", "Saved terrain node vegetation settings survive until the vegetation exists" },
            { "Terrain::saveToXML", "Saved terrain node vegetation settings survive until the vegetation exists" },
            { "TerrainDescriptor::LoadFromXML", "Terrain descriptors round-trip underwater blend tuning" },
            { "TerrainDescriptor::SaveToXML", "Terrain descriptors round-trip underwater blend tuning" },
            { "ToneMapSettings::LoadSceneToneMapSettings", "Scene tone mapping saves only explicit overrides" },
            { "ToneMapSettings::SaveSceneToneMapSettings", "Scene tone mapping saves only explicit overrides" },
            { "Vegetation::loadSettingsFromXML", "Grass camera push settings round-trip and reject invalid values" },
            { "Vegetation::saveSettingsToXML", "Grass camera push settings round-trip and reject invalid values" },
            { "WaterPlane::loadFromXML", "Water settings load from XML before graph insertion" },
            { "WaterPlane::saveToXML", "Water settings load from XML before graph insertion" },
            { "XMLParser::loadFromXML", "Configuration keys load in any case" },
            { "XMLParser::saveToXML", "Configuration keys load in any case" },
        };

        // Load paths whose objects need a GPU device or a live scene graph. The framework smoke test loads them
        // from the named scene.
        constexpr SerializerCoverage SmokeSceneLoads[]
        {
            { "Box3D::loadFromXML", "Projects/Feature Tests/Scenes/TestPhysics" },
            { "EnvironmentProbeComponent::loadFromXML", "Projects/Games/Scenes/WarScene" },
            { "Editor::loadFromXML", "Projects/Games/Scenes/WarScene" },
            { "Material::loadTextureDataFromXML", "Projects/Feature Tests/Scenes/TestNavigation" },
            { "Object3D::loadFromXML", "Projects/Feature Tests/Scenes/TestPhysics" },
            { "RigidBodyComponent::loadFromXML", "Projects/Feature Tests/Scenes/TestPhysics" },
            { "SGNComponent::loadFromXML", "Projects/Games/Scenes/WarScene" },
            { "Scene::loadXML", "Projects/Games/Scenes/WarScene" },
            { "SceneGraph::loadFromXML", "Projects/Games/Scenes/WarScene" },
            { "SceneGraphNode::loadFromXML", "Projects/Games/Scenes/WarScene" },
            { "Sphere3D::loadFromXML", "Projects/Feature Tests/Scenes/TestPhysics" },
            { "SpotLightComponent::loadFromXML", "Projects/Games/Scenes/WarScene" },
        };

        // Scene and node saves, and node reloads, run only from the editor. They are checked by saving WarScene
        // from the editor and diffing the files.
        constexpr std::string_view EditorSaveChecks[]
        {
            "Box3D::saveToXML",
            "Editor::saveToXML",
            "LoadSave::loadNodeFromXML",
            "LoadSave::saveNodeToXML",
            "Material::saveTextureDataToXML",
            "Object3D::saveToXML",
            "SGNComponent::saveToXML",
            "Scene::loadNodeFromXML",
            "Scene::saveNodeToXML",
            "Scene::saveXML",
            "SceneGraph::loadNodeFromXML",
            "SceneGraph::saveNodeToXML",
            "SceneGraph::saveToXML",
            "SceneGraphNode::saveToXML",
            "Sphere3D::saveToXML",
        };

        [[nodiscard]] std::string_view TrimView( std::string_view text ) noexcept
        {
            const size_t first = text.find_first_not_of( " \t\r" );
            if ( first == std::string_view::npos )
            {
                return {};
            }
            return text.substr( first, text.find_last_not_of( " \t\r" ) - first + 1u );
        }

        [[nodiscard]] bool IsSerializerName( const std::string_view name ) noexcept
        {
            const bool prefixed = name.starts_with( "save" ) || name.starts_with( "load" ) || name.starts_with( "Save" ) || name.starts_with( "Load" );
            return prefixed && ( name.ends_with( "XML" ) || name.ends_with( "Settings" ) );
        }

        // A definition is a line that names a save/load function after its return type and does not end in ';'.
        // Members are keyed by their qualified name, free functions by their file name.
        void CollectSerializers( const std::string_view fileStem, const std::string_view contents, vector<string>& serializersOut )
        {
            size_t lineStart = 0u;
            while ( lineStart < contents.size() )
            {
                size_t lineEnd = contents.find( '\n', lineStart );
                if ( lineEnd == std::string_view::npos )
                {
                    lineEnd = contents.size();
                }
                const std::string_view line = TrimView( contents.substr( lineStart, lineEnd - lineStart ) );
                lineStart = lineEnd + 1u;

                const size_t open = line.find( '(' );
                if ( open == std::string_view::npos || line.starts_with( "//" ) || line.starts_with( "#" ) || line.ends_with( ";" ) )
                {
                    continue;
                }

                // A definition names a return type before the function, or a qualified name when the return type
                // sits on the previous line; a call names an object or an unqualified function
                const std::string_view head = TrimView( line.substr( 0u, open ) );
                const size_t tokenStart = head.find_last_of( " \t*&" );
                if ( tokenStart == std::string_view::npos && head.find( "::" ) == std::string_view::npos )
                {
                    continue;
                }
                const std::string_view token = tokenStart == std::string_view::npos ? head : head.substr( tokenStart + 1u );
                if ( token.find( '.' ) != std::string_view::npos || token.find( "->" ) != std::string_view::npos )
                {
                    continue;
                }
                const size_t qualifier = token.rfind( "::" );
                const std::string_view name = qualifier == std::string_view::npos ? token : token.substr( qualifier + 2u );
                if ( !IsSerializerName( name ) )
                {
                    continue;
                }

                string key = qualifier == std::string_view::npos ? string{ fileStem } + "::" + string{ name } : string{ token };
                if ( std::find( serializersOut.begin(), serializersOut.end(), key ) == serializersOut.end() )
                {
                    serializersOut.emplace_back( MOV( key ) );
                }
            }
        }

        [[nodiscard]] string SwapTagCase( const std::string_view text )
        {
            string result{ text };
            bool inTag = false;
            char quote = '\0';
            for ( size_t i = 0u; i < result.size(); ++i )
            {
                const char c = result[i];
                if ( !inTag )
                {
                    inTag = c == '<' && i + 1u < result.size() && result[i + 1u] != '?' && result[i + 1u] != '!';
                    continue;
                }
                if ( quote != '\0' )
                {
                    quote = c == quote ? '\0' : quote;
                }
                else if ( c == '"' || c == '\'' )
                {
                    quote = c;
                }
                else if ( c == '>' )
                {
                    inTag = false;
                }
                else if ( c >= 'a' && c <= 'z' )
                {
                    result[i] = static_cast<char>( c - 'a' + 'A' );
                }
                else if ( c >= 'A' && c <= 'Z' )
                {
                    result[i] = static_cast<char>( c - 'A' + 'a' );
                }
            }
            return result;
        }
    }

    TEST_CASE( "Scene tone mapping saves only explicit overrides", "[xml][postfx]" )
    {
        XML::Document saved;
        const XML::Node root = saved.root();
        SaveSceneToneMapSettings( root, {} );
        CHECK_FALSE( root.child( "postFX" ).valid() );

        const SceneToneMapSettings cases[] = {
            { ToneMapFunction::GT, 1.85f, true },
            { ToneMapFunction::NONE, std::nullopt, false },
            { std::nullopt, 2.f, std::nullopt }
        };
        for ( const SceneToneMapSettings& settings : cases )
        {
            XML::Document snapshot;
            SaveSceneToneMapSettings( snapshot.root(), settings );
            const XML::Node toneMap = snapshot.root().child( "postFX" ).child( "toneMap" );
            REQUIRE( toneMap.valid() );
            CHECK( toneMap.child( "mappingFunction" ).valid() == settings._function.has_value() );
            CHECK( toneMap.child( "manualExposureFactor" ).valid() == settings._manualExposureFactor.has_value() );
            CHECK( toneMap.child( "adaptive" ).valid() == settings._adaptive.has_value() );

            XML::Document reloaded;
            REQUIRE( reloaded.parse( snapshot.toString( XML::Indent::TAB ), XML::Whitespace::KEEP, "scene tone mapping" ) );
            CHECK( LoadSceneToneMapSettings( reloaded.root() ) == settings );
            const SceneToneMapSettings replacement{ std::nullopt, std::nullopt, true };
            SaveSceneToneMapSettings( reloaded.root(), replacement );
            CHECK( LoadSceneToneMapSettings( reloaded.root() ) == replacement );
            SaveSceneToneMapSettings( reloaded.root(), {} );
            CHECK_FALSE( reloaded.root().child( "postFX" ).valid() );
        }
    }

    TEST_CASE( "Scene screen-space shadow overrides round-trip and fall back to global settings", "[xml][postfx][screen_space_shadows]" )
    {
        using namespace ScreenSpaceShadows;
        Configuration config{};
        auto& global = config.rendering.postFX.screenSpaceShadows;
        global.strength = 0.6f;
        global.reach = 0.3f;

        const SceneScreenSpaceShadowSettings cases[] = { {}, { 0.25f, std::nullopt }, { std::nullopt, 1.5f }, { 0.f, 0.75f } };
        for ( const SceneScreenSpaceShadowSettings& settings : cases )
        {
            XML::Document saved;
            SaveSceneScreenSpaceShadowSettings( saved.root(), settings );
            CHECK( saved.root().child( "postFX" ).valid() == ( settings != SceneScreenSpaceShadowSettings{} ) );

            const SceneScreenSpaceShadowSettings loaded = LoadSceneScreenSpaceShadowSettings( saved.root() );
            CHECK( loaded == settings );
            const ScreenSpaceShadowParams params = Resolve( config, loaded );
            CHECK( params._strength == settings._strength.value_or( global.strength ) );
            CHECK( params._reach == settings._reach.value_or( global.reach ) );
        }

        // Clearing one effect's overrides leaves the other's in place
        XML::Document shared;
        SaveSceneToneMapSettings( shared.root(), { std::nullopt, 2.f, std::nullopt } );
        SaveSceneScreenSpaceShadowSettings( shared.root(), { 0.5f, std::nullopt } );
        SaveSceneScreenSpaceShadowSettings( shared.root(), {} );
        CHECK( LoadSceneToneMapSettings( shared.root() )._manualExposureFactor == 2.f );

        XML::Document broken;
        REQUIRE( broken.parse( "<postFX><screenSpaceShadows><strength>-1</strength><reach>wide</reach></screenSpaceShadows></postFX>", XML::Whitespace::KEEP, "broken scene" ) );
        CHECK( LoadSceneScreenSpaceShadowSettings( broken.root() ) == SceneScreenSpaceShadowSettings{} );
    }

    TEST_CASE( "Screen-space shadows are skipped when their settings cannot darken anything", "[postfx][screen_space_shadows]" )
    {
        using namespace ScreenSpaceShadows;
        Configuration config{};
        auto& global = config.rendering.postFX.screenSpaceShadows;
        CHECK( HasEffect( Resolve( config, {} ) ) );
        CHECK_FALSE( HasEffect( Resolve( config, { 0.f, std::nullopt } ) ) );
        CHECK_FALSE( HasEffect( Resolve( config, { std::nullopt, 0.f } ) ) );

        global.strength = 7.f;
        global.sampleCount = 0u;
        global.rayCount = 0u;
        CHECK( Resolve( config, {} )._strength == 1.f );
        CHECK( Resolve( config, {} )._sampleCount == MIN_SAMPLE_COUNT );
        CHECK( Resolve( config, {} )._rayCount == MIN_RAY_COUNT );
        global.sampleCount = U8_MAX;
        global.rayCount = U8_MAX;
        CHECK( Resolve( config, {} )._sampleCount == MAX_SAMPLE_COUNT );
        CHECK( Resolve( config, {} )._rayCount == MAX_RAY_COUNT );

        global.fadeDistance = std::numeric_limits<F32>::quiet_NaN();
        CHECK_FALSE( HasEffect( Resolve( config, {} ) ) );
        global.fadeDistance = 40.f;
        global.thickness = -1.f;
        CHECK_FALSE( HasEffect( Resolve( config, {} ) ) );
    }

    TEST_CASE( "Scene tone mapping follows the active scene and live global settings", "[xml][postfx]" )
    {
        Configuration config{};
        auto& global = config.rendering.postFX.toneMap;
        global.mappingFunction = "ACES";
        global.manualExposureFactor = 3.f;
        global.adaptive = false;
        XML::Document scene;
        REQUIRE( scene.parse( "<postFX><toneMap><mappingFunction>\n  GT  \n</mappingFunction>"
                              "<manualExposureFactor>1.85</manualExposureFactor><adaptive>true</adaptive>"
                              "</toneMap></postFX>", XML::Whitespace::KEEP, "authored scene" ) );
        SceneToneMapSettings authored = LoadSceneToneMapSettings( scene.root() );
        const ToneMapParams expected{ ToneMapFunction::GT, 1.85f, true };
        CHECK( ResolveToneMap( config, authored ) == expected );

        XML::Document legacy;
        REQUIRE( legacy.parse( "<assets>assets.xml</assets>", XML::Whitespace::KEEP, "legacy scene" ) );
        const SceneToneMapSettings inherited = LoadSceneToneMapSettings( legacy.root() );
        CHECK( ResolveToneMap( config, inherited ) == ToneMapParams{ ToneMapFunction::ACES, 3.f, false } );
        CHECK( ResolveToneMap( config, authored ) == expected );
        CHECK_FALSE( config.changed() );

        REQUIRE( scene.parse( "<postFX><toneMap><adaptive>false</adaptive></toneMap></postFX>",
                              XML::Whitespace::KEEP, "partial reload" ) );
        authored = LoadSceneToneMapSettings( scene.root() );
        global.mappingFunction = "REINHARD";
        global.manualExposureFactor = 2.f;
        global.adaptive = true;
        CHECK( ResolveToneMap( config, authored ) == ToneMapParams{ ToneMapFunction::REINHARD, 2.f, false } );
        authored._adaptive.reset();
        CHECK( ResolveToneMap( config, authored ) == ToneMapParams{ ToneMapFunction::REINHARD, 2.f, true } );
        CHECK( ResolveToneMap( config, { ToneMapFunction::NONE, 1.f, true } ) == ToneMapParams{ ToneMapFunction::NONE, 1.f, false } );
    }

    TEST_CASE( "Malformed tone mapping fields inherit without dropping valid siblings", "[xml][postfx]" )
    {
        platformInitRunListener::PlatformInit();
        XML::Document scene;
        const XML::Node toneMap = scene.root().ensureChild( "postFX" ).ensureChild( "toneMap" );
        toneMap.ensureChild( "mappingFunction" ).setText( "\xC3\x84" "CES" );
        toneMap.ensureChild( "adaptive" ).setText( "maybe" );
        const XML::Node manual = toneMap.ensureChild( "manualExposureFactor" );
        manual.setValue( 1.5f );
        CHECK( LoadSceneToneMapSettings( scene.root() ) == SceneToneMapSettings{ std::nullopt, 1.5f, std::nullopt } );
        for ( const char* value : { "nan", "inf", "-1", "0", "1.5oops" } )
        {
            CAPTURE( value );
            manual.setText( value );
            CHECK( LoadSceneToneMapSettings( scene.root() ) == SceneToneMapSettings{} );
        }
    }

    TEST_CASE( "Camera state survives an XML round trip", "[xml][camera]" )
    {
        Camera source{ "xml-round-trip-camera", Camera::Mode::FREE_FLY };
        source.setEye( float3{ 1.5f, -2.25f, 30.f } );
        source.setRotation( Angle::DEGREES_F{ 35.f }, Angle::DEGREES_F{ -12.5f }, Angle::DEGREES_F{ 4.f } );
        source.setAspectRatio( 1.6f );
        source.setVerticalFoV( Angle::DEGREES_F{ 72.f } );
        source.speedFactor( float3{ 2.f, 7.5f, 11.f } );

        XML::Document saved{};
        source.saveToXML( saved.root() );
        REQUIRE( saved.root().child( "camera" ).child( "xml-round-trip-camera" ).valid() );

        Camera loaded{ "xml-round-trip-camera", Camera::Mode::FREE_FLY };
        loaded.loadFromXML( saved.root() );
        CHECK( loaded.snapshot()._eye == source.snapshot()._eye );
        CHECK( loaded.snapshot()._fov == source.snapshot()._fov );
        CHECK( loaded.snapshot()._aspectRatio == source.snapshot()._aspectRatio );
        CHECK( loaded.speedFactor() == source.speedFactor() );

        XML::Document resaved{};
        loaded.saveToXML( resaved.root() );
        CHECK( resaved.toString( XML::Indent::TAB ) == saved.toString( XML::Indent::TAB ) );
    }

    TEST_CASE( "Sampler descriptors survive an XML round trip", "[xml][texture]" )
    {
        SamplerDescriptor source{};
        source._customBorderColour = UColour4{ 12u, 34u, 56u, 78u };
        source._lod = { -4.f, 12.5f, 0.25f };
        source._minFilter = TextureFilter::NEAREST;
        source._magFilter = TextureFilter::LINEAR;
        source._mipSampling = TextureMipSampling::NONE;
        source._wrapU = TextureWrap::CLAMP_TO_EDGE;
        source._wrapV = TextureWrap::MIRROR_REPEAT;
        source._wrapW = TextureWrap::CLAMP_TO_BORDER;
        source._anisotropyLevel = 8u;
        source._borderColour = TextureBorderColour::CUSTOM_INT;
        source._depthCompareFunc = ComparisonFunction::GEQUAL;

        XML::Document saved{};
        const XML::Node node = saved.root().appendChild( "Sampler" );
        XMLParser::saveToXML( source, node );

        const SamplerDescriptor loaded = XMLParser::loadFromXML( node );
        CHECK( loaded == source );

        SECTION( "Missing elements and unknown names load as the defaults" )
        {
            platformInitRunListener::PlatformInit();
            CHECK( XMLParser::loadFromXML( XML::Node{} ) == SamplerDescriptor{} );
            CHECK( XMLParser::loadFromXML( saved.root().appendChild( "EmptySampler" ) ) == SamplerDescriptor{} );

            XML::Document unknown{};
            REQUIRE( unknown.parse( "<Sampler><Filter min=\"BLURRY\" mag=\"\" sampling=\"SOMETIMES\" /><Map U=\"WRAP\" V=\"REPEAT\" />"
                                    "<comparisonFunction>ERROR</comparisonFunction><borderColour r=\"0\" g=\"0\" b=\"0\" a=\"1\" />"
                                    "<customBorderColour r=\"7\" /></Sampler>",
                                    XML::Whitespace::TRIM, "unknown sampler names" ) );
            SamplerDescriptor expected{};
            expected._customBorderColour.r = 7u;
            CHECK( XMLParser::loadFromXML( unknown.root().child( "Sampler" ) ) == expected );
        }

        SECTION( "Comparison and custom colour elements are written only while they are in use" )
        {
            SamplerDescriptor plain{};
            plain._customBorderColour = UColour4{ 12u, 34u, 56u, 78u };
            XMLParser::saveToXML( plain, node );
            CHECK_FALSE( node.child( "comparisonFunction" ).valid() );
            CHECK_FALSE( node.child( "customBorderColour" ).valid() );
            CHECK( node.child( "borderColour" ).text() == "TRANSPARENT_BLACK_INT" );
            CHECK( XMLParser::loadFromXML( node ) == SamplerDescriptor{} );
        }

        SECTION( "A float custom border colour round trips" )
        {
            SamplerDescriptor custom{};
            custom._borderColour = TextureBorderColour::CUSTOM_F32;
            custom._customBorderColour = UColour4{ 255u, 128u, 0u, 200u };
            XML::Document document{};
            const XML::Node customNode = document.root().appendChild( "Sampler" );
            XMLParser::saveToXML( custom, customNode );
            CHECK( XMLParser::loadFromXML( customNode ) == custom );
        }
    }

    TEST_CASE( "Custom border colours fall back to the nearest built-in colour of the same type", "[xml][texture]" )
    {
        CHECK( NearestBuiltInBorderColour( TextureBorderColour::OPAQUE_WHITE_F32, UColour4{ 0u, 0u, 0u, 0u } ) == TextureBorderColour::OPAQUE_WHITE_F32 );

        CHECK( NearestBuiltInBorderColour( TextureBorderColour::CUSTOM_F32, UColour4{ 255u, 255u, 255u, 127u } ) == TextureBorderColour::TRANSPARENT_BLACK_F32 );
        CHECK( NearestBuiltInBorderColour( TextureBorderColour::CUSTOM_F32, UColour4{ 200u, 180u, 160u, 255u } ) == TextureBorderColour::OPAQUE_WHITE_F32 );
        CHECK( NearestBuiltInBorderColour( TextureBorderColour::CUSTOM_F32, UColour4{ 255u, 0u, 0u, 255u } ) == TextureBorderColour::OPAQUE_BLACK_F32 );

        CHECK( NearestBuiltInBorderColour( TextureBorderColour::CUSTOM_INT, UColour4{ 255u, 255u, 255u, 0u } ) == TextureBorderColour::TRANSPARENT_BLACK_INT );
        CHECK( NearestBuiltInBorderColour( TextureBorderColour::CUSTOM_INT, UColour4{ 1u, 1u, 1u, 1u } ) == TextureBorderColour::OPAQUE_WHITE_INT );
        CHECK( NearestBuiltInBorderColour( TextureBorderColour::CUSTOM_INT, UColour4{ 0u, 1u, 1u, 1u } ) == TextureBorderColour::OPAQUE_WHITE_INT );
        CHECK( NearestBuiltInBorderColour( TextureBorderColour::CUSTOM_INT, UColour4{ 0u, 0u, 0u, 1u } ) == TextureBorderColour::OPAQUE_BLACK_INT );
        CHECK( NearestBuiltInBorderColour( TextureBorderColour::CUSTOM_INT, UColour4{ 255u, 0u, 0u, 255u } ) == TextureBorderColour::OPAQUE_BLACK_INT );
    }

    TEST_CASE( "Configuration keys load in any case", "[xml][configuration]" )
    {
        platformInitRunListener::PlatformInit();
        const platformInitRunListener::LocalizationScope localization{};

        const ResourcePath configDirectory = getWorkingDirectory() / "Config";
        XML::Document document{ XML::KeyCase::INSENSITIVE };
        REQUIRE( document.load( configDirectory / "Config.xml", XML::Whitespace::TRIM ) );
        const XML::Node root = document.root().child( "config" );
        REQUIRE( root.valid() );
        REQUIRE( root.ensureChild( "runtime" ).ensureChild( "assetLoaderThreads" ).setValue( 7u ) );
        const string original = document.toString( XML::Indent::TAB );
        const string swapped = SwapTagCase( original );
        REQUIRE( swapped != original );

        const auto suffix = std::chrono::steady_clock::now().time_since_epoch().count();
        const ResourcePath directory = getTemporaryDirectory() / Util::StringFormat<string>( "divide-config-case-{}", suffix );
        REQUIRE( createDirectory( directory ) == FileError::NONE );
        SCOPE_EXIT
        {
            const FileError removeError = removeDirectory( directory );
            DIVIDE_UNUSED( removeError );
        };

        REQUIRE( writeFile( directory, "original.xml", original.c_str(), original.size(), FileType::TEXT ) == FileError::NONE );
        REQUIRE( writeFile( directory, "swapped.xml", swapped.c_str(), swapped.size(), FileType::TEXT ) == FileError::NONE );

        Configuration fromOriginal{};
        Configuration fromSwapped{};
        REQUIRE( XML::loadFromXML( fromOriginal, directory, "original.xml" ) );
        REQUIRE( XML::loadFromXML( fromSwapped, directory, "swapped.xml" ) );
        CHECK( fromOriginal.runtime.assetLoaderThreads == 7u );
        CHECK( fromSwapped.runtime.assetLoaderThreads == 7u );

        REQUIRE( XML::saveToXML( fromOriginal, directory, "original-saved.xml" ) );
        REQUIRE( XML::saveToXML( fromSwapped, directory, "swapped-saved.xml" ) );
        string originalSaved;
        string swappedSaved;
        REQUIRE( readFile( directory, "original-saved.xml", FileType::TEXT, originalSaved ) == FileError::NONE );
        REQUIRE( readFile( directory, "swapped-saved.xml", FileType::TEXT, swappedSaved ) == FileError::NONE );
        // A save keeps the element names it loaded, as iptree did, so the files match apart from case
        const auto lowered = []( string text )
        {
            std::transform( text.begin(), text.end(), text.begin(), []( const char c )
            {
                return c >= 'A' && c <= 'Z' ? static_cast<char>( c - 'A' + 'a' ) : c;
            } );
            return text;
        };
        CHECK( lowered( swappedSaved ) == lowered( originalSaved ) );
    }

    TEST_CASE( "Every XML serializer has round-trip coverage", "[xml][coverage]" )
    {
        platformInitRunListener::PlatformInit();

        const ResourcePath sourceRoot = getWorkingDirectory() / "Source";
        vector<DirectoryEntry> entries;
        REQUIRE( listDirectory( sourceRoot, true, entries ) == FileError::NONE );

        vector<string> serializers;
        for ( const DirectoryEntry& entry : entries )
        {
            const string relativePath{ entry._path.string() };
            const bool skipped = relativePath.find( "ThirdParty" ) != string::npos || relativePath.find( "UnitTests" ) != string::npos;
            const bool source = relativePath.ends_with( ".cpp" ) || relativePath.ends_with( ".h" ) || relativePath.ends_with( ".inl" );
            if ( skipped || !source || entry._type != FileSystemEntryType::FILE )
            {
                continue;
            }

            const FileNameAndPath file = splitPathToNameAndLocation( sourceRoot / entry._path );
            string contents;
            const std::string_view fileName{ file._fileName.c_str() };
            const FileError readError = readFile( file._path, fileName, FileType::TEXT, contents );
            REQUIRE( ( readError == FileError::NONE || readError == FileError::FILE_EMPTY ) );
            if ( contents.find( "XML" ) == string::npos )
            {
                continue;
            }

            CollectSerializers( fileName.substr( 0u, fileName.find( '.' ) ), contents, serializers );
        }
        CHECK( serializers.size() > 60u );

        const auto findCoverage = []( const std::string_view serializer ) -> const SerializerCoverage*
        {
            for ( const SerializerCoverage& entry : RoundTripTests )
            {
                if ( entry._serializer == serializer )
                {
                    return &entry;
                }
            }
            for ( const SerializerCoverage& entry : SmokeSceneLoads )
            {
                if ( entry._serializer == serializer )
                {
                    return &entry;
                }
            }
            return nullptr;
        };
        const auto isEditorSaveCheck = []( const std::string_view serializer )
        {
            return std::find( std::begin( EditorSaveChecks ), std::end( EditorSaveChecks ), serializer ) != std::end( EditorSaveChecks );
        };

        for ( const string& serializer : serializers )
        {
            INFO( "serializer without round-trip coverage: " << serializer );
            CHECK( ( findCoverage( serializer ) != nullptr || isEditorSaveCheck( serializer ) ) );
        }

        const auto& registeredTests = Catch::getRegistryHub().getTestCaseRegistry().getAllTests();
        for ( const SerializerCoverage& entry : RoundTripTests )
        {
            INFO( "coverage entry for " << entry._serializer << " names test '" << entry._evidence << "'" );
            CHECK( std::find( serializers.begin(), serializers.end(), entry._serializer ) != serializers.end() );
            CHECK( std::any_of( registeredTests.begin(), registeredTests.end(), [&entry]( const Catch::TestCaseHandle& test )
            {
                return test.getTestCaseInfo().name == entry._evidence;
            } ) );
        }
        for ( const SerializerCoverage& entry : SmokeSceneLoads )
        {
            INFO( "coverage entry for " << entry._serializer << " names scene '" << entry._evidence << "'" );
            CHECK( std::find( serializers.begin(), serializers.end(), entry._serializer ) != serializers.end() );
            CHECK( pathExists( getWorkingDirectory() / entry._evidence ) );
        }
        for ( const std::string_view entry : EditorSaveChecks )
        {
            INFO( "editor save entry " << entry );
            CHECK( std::find( serializers.begin(), serializers.end(), entry ) != serializers.end() );
        }
    }
}
