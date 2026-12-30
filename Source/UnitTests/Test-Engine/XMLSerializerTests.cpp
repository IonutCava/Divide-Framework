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
            { "Material::loadFromXML", "Only render states set by hand are saved" },
            { "Material::loadRenderStatesFromXML", "Only render states set by hand are saved" },
            { "Material::saveRenderStatesToXML", "Only render states set by hand are saved" },
            { "Material::saveToXML", "Only render states set by hand are saved" },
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
            { "Scene::LoadWindGustSettings", "Scene wind gusts round-trip, default when absent and correct invalid values" },
            { "Scene::SaveWindGustSettings", "Scene wind gusts round-trip, default when absent and correct invalid values" },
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
            { "Quad3D::loadFromXML", "Projects/Feature Tests/Scenes/TestPhysics" },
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
            "Quad3D::saveToXML",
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
            { {}, {}, 1.85f, -6.f, ToneMapFunction::GT, true },
            { {}, {}, std::nullopt, std::nullopt, ToneMapFunction::NONE, false },
            { {}, {}, 2.f, std::nullopt, std::nullopt, std::nullopt },
            { { ._gain = float3{ 1.1f, 1.f, 0.9f }, ._contrast = 1.2f }, {}, std::nullopt, std::nullopt, ToneMapFunction::ACES_PER_CHANNEL, std::nullopt },
            { { ._temperature = -0.25f }, {}, std::nullopt, std::nullopt, std::nullopt, std::nullopt },
            { {}, { ._exposureOffset = -1.f, ._saturation = 0.7f }, std::nullopt, std::nullopt, std::nullopt, std::nullopt }
        };
        for ( const SceneToneMapSettings& settings : cases )
        {
            XML::Document snapshot;
            SaveSceneToneMapSettings( snapshot.root(), settings );
            const XML::Node toneMap = snapshot.root().child( "postFX" ).child( "toneMap" );
            REQUIRE( toneMap.valid() );
            CHECK( toneMap.child( "mappingFunction" ).valid() == settings._function.has_value() );
            CHECK( toneMap.child( "manualExposureFactor" ).valid() == settings._manualExposureFactor.has_value() );
            CHECK( toneMap.child( "minLogLuminance" ).valid() == settings._minLogLuminance.has_value() );
            CHECK( toneMap.child( "adaptive" ).valid() == settings._adaptive.has_value() );
            CHECK( toneMap.child( "grading" ).valid() == ( settings._grading != SceneColourGrading{} ) );
            CHECK( toneMap.child( "nightGrading" ).valid() == ( settings._nightGrading != SceneColourGrading{} ) );

            XML::Document reloaded;
            REQUIRE( reloaded.parse( snapshot.toString( XML::Indent::TAB ), XML::Whitespace::KEEP, "scene tone mapping" ) );
            CHECK( LoadSceneToneMapSettings( reloaded.root() ) == settings );
            const SceneToneMapSettings replacement{ {}, {}, std::nullopt, std::nullopt, std::nullopt, true };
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
        SaveSceneToneMapSettings( shared.root(), { {}, 2.f, std::nullopt, std::nullopt } );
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

    TEST_CASE( "Every tone map function survives a scene save and load", "[xml][postfx]" )
    {
        for ( U8 i = 0u; i < to_base( ToneMapFunction::COUNT ); ++i )
        {
            CAPTURE( Names::toneMapFunctions[i] );
            SceneToneMapSettings settings{};
            settings._function = static_cast<ToneMapFunction>( i );
            XML::Document saved;
            SaveSceneToneMapSettings( saved.root(), settings );
            CHECK( LoadSceneToneMapSettings( saved.root() ) == settings );
        }
        CHECK( std::string_view{ Names::toneMapFunctions[to_base( ToneMapFunction::ACES_PER_CHANNEL )] } == "ACES_PER_CHANNEL" );
    }

    TEST_CASE( "Scene tone mapping follows the active scene and live global settings", "[xml][postfx]" )
    {
        Configuration config{};
        auto& global = config.rendering.postFX.toneMap;
        global.mappingFunction = "ACES";
        global.manualExposureFactor = 3.f;
        global.adaptive = false;
        // A scene that authors no grading takes the global one, whatever look the defaults hold
        const ColourGrading look = ResolveToneMap( config, {} )._grading;
        XML::Document scene;
        REQUIRE( scene.parse( "<postFX><toneMap><mappingFunction>\n  GT  \n</mappingFunction>"
                              "<manualExposureFactor>1.85</manualExposureFactor><adaptive>true</adaptive>"
                              "</toneMap></postFX>", XML::Whitespace::KEEP, "authored scene" ) );
        SceneToneMapSettings authored = LoadSceneToneMapSettings( scene.root() );
        const ToneMapParams expected{ look, 1.85f, global.minLogLuminance, ToneMapFunction::GT, true };
        CHECK( ResolveToneMap( config, authored ) == expected );

        XML::Document legacy;
        REQUIRE( legacy.parse( "<assets>assets.xml</assets>", XML::Whitespace::KEEP, "legacy scene" ) );
        const SceneToneMapSettings inherited = LoadSceneToneMapSettings( legacy.root() );
        CHECK( ResolveToneMap( config, inherited ) == ToneMapParams{ look, 3.f, global.minLogLuminance, ToneMapFunction::ACES, false } );
        CHECK( ResolveToneMap( config, authored ) == expected );
        CHECK_FALSE( config.changed() );

        REQUIRE( scene.parse( "<postFX><toneMap><adaptive>false</adaptive></toneMap></postFX>",
                              XML::Whitespace::KEEP, "partial reload" ) );
        authored = LoadSceneToneMapSettings( scene.root() );
        global.mappingFunction = "REINHARD";
        global.manualExposureFactor = 2.f;
        global.adaptive = true;
        CHECK( ResolveToneMap( config, authored ) == ToneMapParams{ look, 2.f, global.minLogLuminance, ToneMapFunction::REINHARD, false } );
        authored._adaptive.reset();
        CHECK( ResolveToneMap( config, authored ) == ToneMapParams{ look, 2.f, global.minLogLuminance, ToneMapFunction::REINHARD, true } );
        CHECK( ResolveToneMap( config, { {}, {}, 1.f, std::nullopt, ToneMapFunction::NONE, true } ) == ToneMapParams{ look, 1.f, global.minLogLuminance, ToneMapFunction::NONE, false } );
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
        CHECK( LoadSceneToneMapSettings( scene.root() ) == SceneToneMapSettings{ ._manualExposureFactor = 1.5f } );
        for ( const char* value : { "nan", "inf", "-1", "0", "1.5oops" } )
        {
            CAPTURE( value );
            manual.setText( value );
            CHECK( LoadSceneToneMapSettings( scene.root() ) == SceneToneMapSettings{} );
        }
    }

    TEST_CASE( "Scene colour grading round-trips every field and inherits the rest", "[xml][postfx]" )
    {
        platformInitRunListener::PlatformInit();
        Configuration config{};
        auto& global = config.rendering.postFX.toneMap.grading;
        global.contrast = 1.25f;
        global.gain = { 1.f, 0.9f, 0.8f };

        SceneToneMapSettings settings{};
        settings._function = ToneMapFunction::ACES_PER_CHANNEL;
        settings._grading._lift = float3{ 0.01f, 0.02f, 0.03f };
        settings._grading._gamma = float3{ 0.9f, 1.f, 1.1f };
        settings._grading._gain = float3{ 1.2f, 1.1f, 1.f };
        settings._grading._temperature = 0.15f;
        settings._grading._tint = -0.05f;
        settings._grading._exposureOffset = 0.5f;
        settings._grading._contrast = 1.1f;
        settings._grading._saturation = 0.85f;
        settings._grading._vibrance = 0.2f;

        XML::Document saved;
        SaveSceneToneMapSettings( saved.root(), settings );
        XML::Document reloaded;
        REQUIRE( reloaded.parse( saved.toString( XML::Indent::TAB ), XML::Whitespace::KEEP, "scene grading" ) );
        CHECK( LoadSceneToneMapSettings( reloaded.root() ) == settings );

        const ColourGrading expected{ float3{ 0.01f, 0.02f, 0.03f }, float3{ 0.9f, 1.f, 1.1f }, float3{ 1.2f, 1.1f, 1.f },
                                      0.15f, -0.05f, 0.5f, 1.1f, 0.85f, 0.2f };
        CHECK( ResolveToneMap( config, settings )._grading == expected );

        XML::Document partial;
        REQUIRE( partial.parse( "<postFX><toneMap><grading><saturation>0.5</saturation></grading></toneMap></postFX>",
                                XML::Whitespace::KEEP, "partial grading" ) );
        const SceneToneMapSettings authored = LoadSceneToneMapSettings( partial.root() );
        CHECK( authored == SceneToneMapSettings{ { ._saturation = 0.5f } } );
        ColourGrading inherited = ResolveToneMap( Configuration{}, {} )._grading;
        inherited._gain = { 1.f, 0.9f, 0.8f };
        inherited._contrast = 1.25f;
        inherited._saturation = 0.5f;
        CHECK( ResolveToneMap( config, authored )._grading == inherited );
        global.contrast = 0.75f;
        CHECK( ResolveToneMap( config, authored )._grading._contrast == 0.75f );

        SaveSceneToneMapSettings( partial.root(), {} );
        CHECK_FALSE( partial.root().child( "postFX" ).valid() );
    }

    TEST_CASE( "A scene's night grading takes over as the sky darkens", "[xml][postfx]" )
    {
        Configuration config{};
        SceneToneMapSettings settings{};
        settings._grading._exposureOffset = 0.5f;
        settings._grading._contrast = 1.1f;
        const ColourGrading day = ResolveToneMap( config, settings )._grading;
        CHECK( ResolveToneMap( config, settings, 1.f )._grading == day );

        settings._nightGrading._exposureOffset = -1.5f;
        settings._nightGrading._gain = float3{ 0.8f, 0.9f, 1.f };
        CHECK( ResolveToneMap( config, settings, 0.f )._grading == day );

        const ColourGrading night = ResolveToneMap( config, settings, 1.f )._grading;
        CHECK( night._exposureOffset == -1.5f );
        CHECK( night._gain == float3{ 0.8f, 0.9f, 1.f } );
        CHECK( night._contrast == Catch::Approx( 1.1f ) );
        CHECK( night._saturation == Catch::Approx( day._saturation ) );

        const ColourGrading dusk = ResolveToneMap( config, settings, 0.25f )._grading;
        CHECK( dusk._exposureOffset == Catch::Approx( 0.f ).margin( 1e-6f ) );
        CHECK( ResolveToneMap( config, settings, 7.f )._grading == night );
    }

    TEST_CASE( "A scene meters its own deep shade by day and the global limit by night", "[xml][postfx]" )
    {
        Configuration config{};
        config.rendering.postFX.toneMap.minLogLuminance = -4.f;
        SceneToneMapSettings settings{};
        CHECK( ResolveToneMap( config, settings )._minLogLuminance == -4.f );

        settings._minLogLuminance = -7.f;
        CHECK( ResolveToneMap( config, settings )._minLogLuminance == -7.f );
        CHECK( ResolveToneMap( config, settings, 1.f )._minLogLuminance == -4.f );
        CHECK( ResolveToneMap( config, settings, 0.5f )._minLogLuminance == Catch::Approx( -5.5f ) );
        CHECK( ResolveToneMap( config, settings, 7.f )._minLogLuminance == -4.f );

        settings._minLogLuminance = -100.f;
        CHECK( ResolveToneMap( config, settings )._minLogLuminance == Config::ColourGrading::LOWEST_MIN_LOG_LUMINANCE );

        // The meter always has a range to divide by
        settings._minLogLuminance = 0.f;
        config.rendering.postFX.toneMap.maxLogLuminance = 0.f;
        CHECK( ResolveToneMap( config, settings )._minLogLuminance == -Config::ColourGrading::LEAST_LOG_LUMINANCE_RANGE );
    }

    TEST_CASE( "Malformed and out-of-range grading values never reach the shader", "[xml][postfx]" )
    {
        platformInitRunListener::PlatformInit();
        XML::Document scene;
        const XML::Node grading = scene.root().ensureChild( "postFX" ).ensureChild( "toneMap" ).ensureChild( "grading" );
        grading.ensureChild( "contrast" ).setText( "nan" );
        grading.ensureChild( "tint" ).setText( "warm" );
        grading.ensureChild( "vibrance" ).setValue( 0.25f );
        const XML::Node lift = grading.ensureChild( "lift" );
        lift.setAttribute( "r", 0.1f );
        lift.setAttribute( "g", 0.1f );
        CHECK( LoadSceneToneMapSettings( scene.root() ) == SceneToneMapSettings{ { ._vibrance = 0.25f } } );

        Configuration config{};
        auto& global = config.rendering.postFX.toneMap.grading;
        global.saturation = std::numeric_limits<F32>::quiet_NaN();
        global.gamma = { 0.f, 1.f, 100.f };
        SceneToneMapSettings wild{};
        wild._grading._exposureOffset = 64.f;
        wild._grading._temperature = -3.f;
        const ColourGrading resolved = ResolveToneMap( config, wild )._grading;
        CHECK( resolved._saturation == 1.f );
        CHECK( resolved._gamma == float3{ Config::ColourGrading::MIN_GAMMA, 1.f, Config::ColourGrading::MAX_GAMMA } );
        CHECK( resolved._exposureOffset == Config::ColourGrading::MAX_EXPOSURE_OFFSET );
        CHECK( resolved._temperature == -Config::ColourGrading::MAX_WHITE_BALANCE );
    }

    TEST_CASE( "Identity colour grading asks the shader for no work", "[postfx]" )
    {
        // A scene that authors every control as neutral takes nothing from the default look
        XML::Document neutral;
        REQUIRE( neutral.parse( "<postFX><toneMap><grading><lift r=\"0\" g=\"0\" b=\"0\"/><gamma r=\"1\" g=\"1\" b=\"1\"/><gain r=\"1\" g=\"1\" b=\"1\"/>"
                                "<temperature>0</temperature><tint>0</tint><exposureOffset>0</exposureOffset><contrast>1</contrast>"
                                "<saturation>1</saturation><vibrance>0</vibrance></grading></toneMap></postFX>",
                                XML::Whitespace::KEEP, "neutral grading" ) );
        Configuration config{};
        auto& look = config.rendering.postFX.toneMap.grading;
        look.lift = look.gamma = look.gain = float3{ 0.05f, 1.1f, 1.2f };
        look.temperature = look.tint = look.exposureOffset = look.contrast = look.saturation = look.vibrance = 0.5f;
        CHECK_FALSE( IsIdentity( ResolveToneMap( config, {} )._grading ) );
        CHECK( IsIdentity( ResolveToneMap( config, LoadSceneToneMapSettings( neutral.root() ) )._grading ) );

        const ColourGradingShaderData identity = ComputeColourGradingShaderData( {} );
        CHECK_FALSE( identity._hasSceneGrade );
        CHECK_FALSE( identity._hasDisplayGrade );

        ColourGrading display{};
        display._gamma = { 1.f, 1.f, 2.f };
        CHECK_FALSE( IsIdentity( display ) );
        const ColourGradingShaderData displayData = ComputeColourGradingShaderData( display );
        CHECK_FALSE( displayData._hasSceneGrade );
        CHECK( displayData._hasDisplayGrade );
        CHECK( displayData._inverseGamma == float3{ 1.f, 1.f, 0.5f } );

        const auto apply = []( const ColourGradingShaderData& data, const float3& colour )
        {
            return float3{ Dot( data._sceneMatrix[0], colour ), Dot( data._sceneMatrix[1], colour ), Dot( data._sceneMatrix[2], colour ) };
        };
        const float3 grey{ 0.18f };
        const float3 leaf{ 0.1f, 0.4f, 0.05f };

        ColourGrading scene{};
        scene._saturation = 0.f;
        ColourGradingShaderData sceneData = ComputeColourGradingShaderData( scene );
        CHECK( sceneData._hasSceneGrade );
        CHECK_FALSE( sceneData._hasDisplayGrade );
        CHECK( apply( sceneData, grey ).compare( grey, 0.0005f ) );
        const float3 desaturated = apply( sceneData, leaf );
        CHECK( desaturated.compare( float3{ desaturated.g }, 0.0005f ) );

        scene = {};
        scene._exposureOffset = 1.f;
        CHECK( apply( ComputeColourGradingShaderData( scene ), leaf ).compare( leaf * 2.f, 0.0005f ) );

        scene = {};
        scene._temperature = 0.5f;
        const float3 warm = apply( ComputeColourGradingShaderData( scene ), grey );
        CHECK( warm.r > grey.r );
        CHECK( warm.b < grey.b );
        scene._temperature = 0.f;
        scene._tint = 0.5f;
        const float3 magenta = apply( ComputeColourGradingShaderData( scene ), grey );
        CHECK( magenta.g < grey.g );
        CHECK( magenta.r > grey.r );
    }

    TEST_CASE( "Colour grading shader data stays finite at every limit", "[postfx]" )
    {
        Configuration config{};
        for ( const F32 sign : { -1.f, 1.f } )
        {
            for ( const F32 colourLimit : { -1000.f, 1000.f } )
            {
                CAPTURE( sign, colourLimit );
                SceneToneMapSettings extreme{};
                extreme._grading._lift           = float3{ colourLimit };
                extreme._grading._gamma          = float3{ colourLimit };
                extreme._grading._gain           = float3{ colourLimit };
                extreme._grading._temperature    = sign * 1000.f;
                extreme._grading._tint           = -sign * 1000.f;
                extreme._grading._exposureOffset = sign * 1000.f;
                extreme._grading._contrast       = sign * 1000.f;
                extreme._grading._saturation     = sign * 1000.f;
                extreme._grading._vibrance       = sign * 1000.f;

                const ColourGradingShaderData data = ComputeColourGradingShaderData( ResolveToneMap( config, extreme )._grading );
                for ( const float3& value : { data._sceneMatrix[0], data._sceneMatrix[1], data._sceneMatrix[2], data._lift, data._inverseGamma, data._gain } )
                {
                    CHECK( std::isfinite( value.x ) );
                    CHECK( std::isfinite( value.y ) );
                    CHECK( std::isfinite( value.z ) );
                }
                CHECK( std::isfinite( data._contrast ) );
                CHECK( data._contrast > 0.f );
                CHECK( std::isfinite( data._vibrance ) );
            }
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

    TEST_CASE( "The server address survives an XML round trip", "[xml][configuration]" )
    {
        platformInitRunListener::PlatformInit();
        const platformInitRunListener::LocalizationScope localization{};

        const auto suffix = std::chrono::steady_clock::now().time_since_epoch().count();
        const ResourcePath directory = getTemporaryDirectory() / Util::StringFormat<string>( "divide-server-address-{}", suffix );
        REQUIRE( createDirectory( directory ) == FileError::NONE );
        SCOPE_EXIT
        {
            const FileError removeError = removeDirectory( directory );
            DIVIDE_UNUSED( removeError );
        };

        constexpr std::string_view SHARED = "<config><serverAddress>192.0.2.7</serverAddress></config>";
        REQUIRE( writeFile( directory, "Config.xml", SHARED.data(), SHARED.size(), FileType::TEXT ) == FileError::NONE );

        Configuration loaded{};
        REQUIRE( XML::loadFromXML( loaded, directory, "Config.xml" ) );
        CHECK( loaded.serverAddress == "192.0.2.7" );

        loaded.serverAddress = "host.example";
        REQUIRE( XML::saveToXML( loaded, directory, "saved.xml" ) );
        Configuration saved{};
        REQUIRE( XML::loadFromXML( saved, directory, "saved.xml" ) );
        CHECK( saved.serverAddress == "host.example" );

        // Joining a host is a personal setting, so it must also reach the user's own file
        const ResourcePath personal = directory / "UserData";
        Configuration settings{};
        REQUIRE( settings.loadSettings( directory, personal, "Config.xml" ) );
        settings.serverAddress = "198.51.100.3";
        settings.changed( true );
        settings.save();
        Configuration next{};
        REQUIRE( next.loadSettings( directory, personal, "Config.xml" ) );
        CHECK( next.serverAddress == "198.51.100.3" );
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
