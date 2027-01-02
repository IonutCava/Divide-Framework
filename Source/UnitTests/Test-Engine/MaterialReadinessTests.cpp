// Copyright (c) 2026 DIVIDE-Studio

#include "UnitTests/unitTestCommon.h"
#include "Utility/Headers/XMLNode.h"
#include "UnitTests/Test-Engine/KernelTestAccess.h"
#include "UnitTests/Test-Platform/TemporaryDirectory.h"
#include "UnitTests/Test-Engine/GFXDeviceTestAccess.h"
#include "UnitTests/Test-Engine/AllocationTrackerTestAccess.h"
#include "UnitTests/Test-Engine/ConsoleScope.h"

#include "Core/Headers/Application.h"
#include "Core/Headers/Configuration.h"
#include "Core/Headers/Kernel.h"
#include "Core/Headers/PlatformContext.h"
#include "Core/Resources/Headers/ResourceCache.h"
#include "Core/Resources/Headers/ResourcePreload.h"
#include "Geometry/Material/Headers/LegacyMaterialConversion.h"
#include "Geometry/Material/Headers/Material.h"
#include "Geometry/Material/Headers/MaterialAppearance.h"
#include "Managers/Headers/ProjectManager.h"
#include "Managers/Headers/RenderPassManager.h"
#include "Platform/File/Headers/FileManagement.h"
#include "Platform/Headers/PlatformRuntime.h"
#include "Platform/Video/Headers/GFXDevice.h"
#include "Rendering/Lighting/ShadowMapping/Headers/ShadowMap.h"
#include "Rendering/RenderPass/Headers/NodeBufferedData.h"
#include "Utility/Headers/ImageTools.h"

namespace Divide
{
    TEST_CASE("Material coverage revisions track alpha, cull, shader and resource changes", "[materials][worldAO]")
    {
        Material material{ResourceDescriptor<Material>{"coverage-revision-test"}};
        auto ret = material.update(0u);
        DIVIDE_UNUSED(ret);
        U64 revision = material.coverageRevision();
        ret = material.update(0u);
        DIVIDE_UNUSED(ret);
        CHECK(material.coverageRevision() == revision);

        material.properties().baseColour(FColour4(1.f, 1.f, 1.f, 0.5f));
        ret = material.update(0u);
        DIVIDE_UNUSED(ret);
        CHECK(material.coverageRevision() > revision);
        revision = material.coverageRevision();

        material.properties().alphaCutoff( 0.25f );
        ret = material.update( 0u );
        DIVIDE_UNUSED( ret );
        CHECK( material.coverageRevision() > revision );
        revision = material.coverageRevision();

        material.properties().doubleSided(true);
        ret = material.update(0u);
        DIVIDE_UNUSED(ret);
        CHECK(material.coverageRevision() > revision);
        revision = material.coverageRevision();

        material.setTextureOperation(TextureSlot::UNIT0, TextureOperation::REPLACE);
        CHECK(material.coverageRevision() > revision);
        revision = material.coverageRevision();

        material.setTextureUVMapping(TextureSlot::UNIT0, 0u, UVTransform{ ._offset = { 0.25f, 0.f } });
        CHECK(material.coverageRevision() > revision);
        revision = material.coverageRevision();
        material.setTextureUVMapping(TextureSlot::UNIT0, 0u, UVTransform{ ._offset = { 0.5f, 0.f } });
        CHECK(material.coverageRevision() > revision);
        revision = material.coverageRevision();
        material.setTextureUVMapping(TextureSlot::UNIT0, 0u, UVTransform{ ._offset = { 0.5f, 0.f } });
        CHECK(material.coverageRevision() == revision);

        material.setRenderStateBlock(RenderStateBlock{}, RenderStage::SHADOW, RenderPassType::MAIN_PASS);
        CHECK(material.coverageRevision() > revision);
    }

    TEST_CASE( "A colour metalness map without a roughness map is read as packed metallic-roughness", "[materials][texture]" )
    {
        // A glTF metallic-roughness image reports colour channels both as a source image and as its DDS cache copy
        for ( const GFXImageFormat format : { GFXImageFormat::RGB, GFXImageFormat::RGBA, GFXImageFormat::BC1, GFXImageFormat::BC1a, GFXImageFormat::BC3, GFXImageFormat::BC7 } )
        {
            CHECK( Material::Properties::UsesPackedMetallicRoughness( NumChannels( format ), false ) );
            // A separate roughness map means the metalness map is not packed, whatever block format the cache stored it in
            CHECK_FALSE( Material::Properties::UsesPackedMetallicRoughness( NumChannels( format ), true ) );
        }

        for ( const GFXImageFormat format : { GFXImageFormat::RED, GFXImageFormat::RG, GFXImageFormat::BC4u, GFXImageFormat::BC5u } )
        {
            CHECK_FALSE( Material::Properties::UsesPackedMetallicRoughness( NumChannels( format ), false ) );
        }

        CHECK_FALSE( Material::Properties::UsesPackedMetallicRoughness( U8_ZERO, false ) );
    }

    TEST_CASE("Material shader defines toggle once and request a shader rebuild", "[materials][shader]")
    {
        Material material{ResourceDescriptor<Material>{"shader-define-toggle-test"}};
        auto ret = material.update(0u);
        DIVIDE_UNUSED(ret);
        const auto hasDefine = [&material](const ShaderType type)
        {
            const ModuleDefines& defines = material.shaderDefines(type);
            return eastl::find_if(defines.begin(), defines.end(), [](const ModuleDefine& entry)
            {
                return entry._define == "TOGGLED_DEFINE";
            }) != defines.end();
        };
        const auto needsNewShader = [&material]()
        {
            return (material.update(0u) & to_base(MaterialUpdateResult::NEW_SHADER)) != 0u;
        };

        CHECK(material.setShaderDefine(ShaderType::VERTEX, "TOGGLED_DEFINE", true));
        CHECK(hasDefine(ShaderType::VERTEX));
        CHECK_FALSE(hasDefine(ShaderType::FRAGMENT));
        CHECK(needsNewShader());

        CHECK_FALSE(material.setShaderDefine(ShaderType::VERTEX, "TOGGLED_DEFINE", true));
        CHECK(material.shaderDefines(ShaderType::VERTEX).size() == 1u);
        CHECK_FALSE(needsNewShader());

        CHECK(material.setShaderDefine(ShaderType::COUNT, "TOGGLED_DEFINE", true));
        for (U8 i = 0u; i < to_base(ShaderType::COUNT); ++i)
        {
            CAPTURE(i);
            CHECK(hasDefine(static_cast<ShaderType>(i)));
            CHECK(material.shaderDefines(static_cast<ShaderType>(i)).size() == 1u);
        }
        CHECK(needsNewShader());

        CHECK(material.setShaderDefine(ShaderType::COUNT, "TOGGLED_DEFINE", false));
        for (U8 i = 0u; i < to_base(ShaderType::COUNT); ++i)
        {
            CAPTURE(i);
            CHECK_FALSE(hasDefine(static_cast<ShaderType>(i)));
        }
        CHECK(needsNewShader());
        CHECK_FALSE(material.setShaderDefine(ShaderType::COUNT, "TOGGLED_DEFINE", false));
        CHECK_FALSE(needsNewShader());
    }

    namespace Attorney
    {
    class MaterialTestAccess
    {
    public:
        using TransparencyInputs = Material::TransparencyInputs;

        [[nodiscard]] static ShaderProgramInfo& Slot( Material& material, const RenderStagePass pass )
        {
            return material.shaderInfo( pass );
        }

        [[nodiscard]] static ShaderProgramInfo& DebugSlot( Material& material, const RenderStagePass pass )
        {
            return material.debugShaderInfo( pass );
        }

        static void DebugSlotView( Material& material, const RenderStagePass pass, const MaterialDebugFlag view )
        {
            material._debugViews[to_base( pass._passType )][to_base( pass._variant )] = view;
        }

        [[nodiscard]] static bool RequiredViewPending( const Material& material, const RenderStagePass pass )
        {
            return material.requiredViewPending( pass );
        }

        static void SetTexturePresence( Material& material, const TextureSlot slot, const bool present, const bool useInGeometryPasses = false )
        {
            Material::TextureInfo& texture = material._textures[to_base( slot )];
            texture._ptr = present ? Handle<Texture>{ ._generation = 0u, ._index = 1u } : INVALID_HANDLE<Texture>;
            texture._useInGeometryPasses = useInGeometryPasses;
        }

        static void AppendTextureDefines( const Material& material,
                                          ShaderProgramDescriptor& descriptorInOut,
                                          const bool prePass,
                                          const bool shadowPass )
        {
            material.appendTextureShaderDefines( descriptorInOut, prePass, shadowPass );
        }

        static void ComputeShaderDefines( const Material& material,
                                          ShaderProgramDescriptor& descriptorInOut,
                                          const RenderStagePass pass )
        {
            material.computeAndAppendShaderDefines( descriptorInOut, pass );
        }

        [[nodiscard]] static bool HasCommonInputs( const ShaderProgramDescriptor& descriptor )
        {
            return Material::HasCommonMaterialInputs( descriptor );
        }

        [[nodiscard]] static U16 FallbackSlots( const ShaderProgramDescriptor& descriptor )
        {
            return Material::FallbackTextureSlots( descriptor );
        }

        static void AddCommonBindings( DescriptorSet& descriptorInOut,
                                       const ImageView& fallback,
                                       const SamplerDescriptor sampler )
        {
            constexpr U16 SLOTS = to_U16( ( 1u << to_base( TextureSlot::UNIT0 ) ) |
                                          ( 1u << to_base( TextureSlot::OPACITY ) ) );
            AddFallbackBindings( descriptorInOut, SLOTS, fallback, sampler );
        }

        static void AddFallbackBindings( DescriptorSet& descriptorInOut,
                                         const U16 slots,
                                         const ImageView& fallback,
                                         const SamplerDescriptor sampler )
        {
            Material::AddMissingCommonMaterialBindings( descriptorInOut, slots, fallback, sampler );
        }

        [[nodiscard]] static TranslucencySource SelectTransparency( const TransparencyInputs& inputs )
        {
            return Material::SelectTranslucencySource( inputs );
        }

        [[nodiscard]] static U32 ExtensionOffset( const Material& material )
        {
            return material._extensionOffset.load( std::memory_order_acquire );
        }

        [[nodiscard]] static bool AlphaTestedFromContent( const TranslucencySource source, const TransparencyInputs& inputs )
        {
            return Material::AlphaTestedFromContent( source, inputs );
        }

        [[nodiscard]] static bool AlphaToCoverageTarget( const RenderStagePass pass, const bool depthFirst, const Configuration& config )
        {
            return Material::AlphaToCoverageTarget( pass, depthFirst, config );
        }

        [[nodiscard]] static bool ComputesRoughness( const RenderStagePass pass, const bool alphaTested )
        {
            return Material::ComputesRoughness( pass, alphaTested );
        }

        [[nodiscard]] static I64 TextureSortKey( const Material& material )
        {
            const RenderStagePass pass{ RenderStage::DISPLAY, RenderPassType::MAIN_PASS };
            I64 shaderKey    = 0;
            I64 textureKey   = 0;
            bool transparent = false;
            material.getSortKeys( pass, shaderKey, textureKey, transparent );
            return textureKey;
        }

        [[nodiscard]] static bool ShadersOutdated( const Material& material )
        {
            return material.shadersOutdated();
        }

        [[nodiscard]] static DescriptorSet& CachedMainDescriptor( Material& material )
        {
            return material._descriptorSetMainPass;
        }
    };
    }

    using Attorney::MaterialTestAccess;

    namespace
    {
        [[nodiscard]] ShaderProgramDescriptor MaterialProgram( const char* vertexFile, const char* fragmentFile, const char* fragmentVariant = "" )
        {
            ShaderProgramDescriptor descriptor{};
            ShaderModuleDescriptor vertex{};
            vertex._moduleType = ShaderType::VERTEX;
            vertex._sourceFile = vertexFile;
            ShaderModuleDescriptor fragment{};
            fragment._moduleType = ShaderType::FRAGMENT;
            fragment._sourceFile = fragmentFile;
            fragment._variant = fragmentVariant;
            descriptor._modules.push_back( vertex );
            descriptor._modules.push_back( fragment );
            return descriptor;
        }

        [[nodiscard]] const DescriptorSetBinding* FindBinding( const DescriptorSet& descriptor, const U8 slot )
        {
            for ( U8 i = 0u; i < descriptor._bindingCount; ++i )
            {
                if ( descriptor._bindings[i]._slot == slot )
                {
                    return &descriptor._bindings[i];
                }
            }
            return nullptr;
        }

        [[nodiscard]] ShaderProgramDescriptor InputProgram( const bool shareNormalMap,
                                                            const char* fragment,
                                                            const char* variant = "" )
        {
            const char* const vertex = shareNormalMap ? "customVertex.glsl" : "baseVertexShaders.glsl";

            ShaderProgramDescriptor descriptor = MaterialProgram( vertex, fragment, variant );
            if ( shareNormalMap )
            {
                descriptor._modules.front()._defines.emplace_back( "SHARE_NORMAL_MAP_SLOT", true );
            }
            return descriptor;
        }

        class GatedResource final : public CachedResource
        {
        public:
            explicit GatedResource( const ResourceDescriptor<GatedResource>& descriptor )
                : CachedResource( descriptor, "GatedResource" )
                , _fail( descriptor.flag() )
            {
            }

            bool load( PlatformContext& context ) override
            {
                TaskPool& loader = context.taskPool( TaskPoolType::ASSET_LOADER );
                s_started.store( true );
                const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds( 10 );
                while ( !s_release.load() && std::chrono::steady_clock::now() < deadline )
                {
                    if ( !loader.threadWaiting() )
                    {
                        std::this_thread::yield();
                    }
                    s_waits.fetch_add( 1u );
                }
                s_timedOut.store( !s_release.load() );
                return !_fail && !s_timedOut.load();
            }

            static inline std::atomic_bool s_started{ false };
            static inline std::atomic_bool s_release{ false };
            static inline std::atomic_bool s_timedOut{ false };
            static inline std::atomic_uint s_waits{ 0u };

        private:
            bool _fail;
        };

        struct ResourceLoaderScope
        {
            ResourceLoaderScope()
            {
                CHECK( _context.taskPool( TaskPoolType::ASSET_LOADER ).init( 1u ) );
                InitConditionalWait( _context );
                ResourceCache::Init( RenderAPI::None, _context );
                GatedResource::s_started  = false;
                GatedResource::s_release  = false;
                GatedResource::s_timedOut = false;
            }

            ~ResourceLoaderScope()
            {
                ResourceCache::Stop();
                _context.taskPool( TaskPoolType::ASSET_LOADER ).shutdown();
            }

            platformInitRunListener::LocalizationScope _localization{};
            Application _app;
            PlatformContext _context{ _app };
        };

        void FinishLoad( Handle<GatedResource>& handle, const std::atomic_uint& pending )
        {
            GatedResource::s_release = true;
            while ( pending.load() != 0u )
            {
                PlatformContextIdleCall();
                std::this_thread::yield();
            }
            DestroyResource( handle, true );
        }
    }

    TEST_CASE( "Standard material texture presence shares shader identities", "[materials][shader][render_smoke]" )
    {
        Material material{ ResourceDescriptor<Material>{ "common-input-test" } };
        SCOPE_EXIT
        {
            MaterialTestAccess::SetTexturePresence( material, TextureSlot::UNIT0, false );
            MaterialTestAccess::SetTexturePresence( material, TextureSlot::OPACITY, false );
        };

        struct ProgramCase
        {
            bool        _shareNormalMap;
            const char* _fragment;
            const char* _variant;
            bool        _prePass;
            bool        _shadowPass;
        };
        constexpr std::array CASES
        {
            ProgramCase{ false, "material.glsl", "", false, false },
            ProgramCase{ false, "depthPass.glsl", "PrePass", true, false },
            ProgramCase{ false, "depthPass.glsl", "Shadow.VSM", false, true },
            ProgramCase{ false, "depthPass.glsl", "Shadow", false, true },
            ProgramCase{ true, "material.glsl", "", false, false },
            ProgramCase{ true, "depthPass.glsl", "Shadow.VSM", false, true },
            ProgramCase{ true, "depthPass.glsl", "Shadow", false, true }
        };
        for ( const ProgramCase& test : CASES )
        {
            CAPTURE( test._shareNormalMap, test._fragment, test._variant );
            size_t expectedHash = 0u;
            for ( const bool albedo : { false, true } )
            {
                for ( const bool opacity : { false, true } )
                {
                    MaterialTestAccess::SetTexturePresence( material, TextureSlot::UNIT0, albedo );
                    MaterialTestAccess::SetTexturePresence( material, TextureSlot::OPACITY, opacity );
                    ShaderProgramDescriptor descriptor = InputProgram( test._shareNormalMap, test._fragment, test._variant );
                    MaterialTestAccess::AppendTextureDefines( material, descriptor, test._prePass, test._shadowPass );
                    CHECK( MaterialTestAccess::HasCommonInputs( descriptor ) );
                    if ( !albedo && !opacity )
                    {
                        expectedHash = GetHash( descriptor );
                    }
                    else
                    {
                        CHECK( GetHash( descriptor ) == expectedHash );
                    }
                }
            }
        }
    }

    TEST_CASE( "Vertex stages opt into a shared normal map slot", "[materials][shader][render_smoke]" )
    {
        Material material{ ResourceDescriptor<Material>{ "shared-normal-slot-test" } };
        SCOPE_EXIT
        {
            MaterialTestAccess::SetTexturePresence( material, TextureSlot::NORMALMAP, false );
        };

        const auto declaresNormalMap = []( const ShaderProgramDescriptor& descriptor )
        {
            return std::ranges::any_of( descriptor._globalDefines, []( const ModuleDefine& define )
            {
                return define._define == "USE_NORMALMAP_TEXTURE";
            } );
        };

        struct ProgramCase
        {
            bool        _shareNormalMap;
            const char* _fragment;
            const char* _variant;
            bool        _prePass;
            bool        _shadowPass;
            bool        _vertexOnly;
            bool        _declaresNormalMap;
        };
        constexpr std::array CASES
        {
            ProgramCase{ true, "material.glsl", "", false, false, false, true },
            ProgramCase{ true, "depthPass.glsl", "PrePass", true, false, false, true },
            ProgramCase{ true, "depthPass.glsl", "PrePass", true, false, true, true },
            ProgramCase{ true, "depthPass.glsl", "Shadow.VSM", false, true, false, false },
            ProgramCase{ false, "material.glsl", "", false, false, false, false },
            // A custom fragment variant gets no fallback, so it must not declare a slot the material leaves empty
            ProgramCase{ true, "material.glsl", "Custom", false, false, false, false }
        };
        for ( const ProgramCase& test : CASES )
        {
            CAPTURE( test._shareNormalMap, test._fragment, test._variant, test._vertexOnly );
            const auto program = [&test, &material]
            {
                ShaderProgramDescriptor descriptor = InputProgram( test._shareNormalMap, test._fragment, test._variant );
                if ( test._vertexOnly )
                {
                    descriptor._modules.pop_back();
                }
                MaterialTestAccess::AppendTextureDefines( material, descriptor, test._prePass, test._shadowPass );
                return descriptor;
            };

            MaterialTestAccess::SetTexturePresence( material, TextureSlot::NORMALMAP, false );
            const ShaderProgramDescriptor missing = program();
            CHECK( declaresNormalMap( missing ) == test._declaresNormalMap );
            // The material leaves the slot empty, so the program must receive a fallback for it
            const U16 slots = MaterialTestAccess::FallbackSlots( missing );
            CHECK( ( ( slots & ( 1u << to_base( TextureSlot::NORMALMAP ) ) ) != 0u ) ==
                   ( test._declaresNormalMap && !test._vertexOnly ) );

            MaterialTestAccess::SetTexturePresence( material, TextureSlot::NORMALMAP, true );
            const ShaderProgramDescriptor present = program();
            if ( test._declaresNormalMap )
            {
                CHECK( GetHash( present ) == GetHash( missing ) );
            }
        }

        MaterialTestAccess::SetTexturePresence( material, TextureSlot::NORMALMAP, false );
        ShaderProgramDescriptor unmarked = MaterialProgram( "tree.glsl", "material.glsl" );
        MaterialTestAccess::AppendTextureDefines( material, unmarked, false, false );
        CHECK_FALSE( declaresNormalMap( unmarked ) );
        CHECK_FALSE( MaterialTestAccess::HasCommonInputs( unmarked ) );

        ShaderProgramDescriptor fragmentOnly = MaterialProgram( "customVertex.glsl", "material.glsl" );
        fragmentOnly._modules.back()._defines.emplace_back( "SHARE_NORMAL_MAP_SLOT", true );
        MaterialTestAccess::AppendTextureDefines( material, fragmentOnly, false, false );
        CHECK_FALSE( declaresNormalMap( fragmentOnly ) );
        CHECK( MaterialTestAccess::FallbackSlots( fragmentOnly ) == 0u );

        ShaderProgramDescriptor extraDefineProgram = InputProgram( true, "material.glsl" );
        extraDefineProgram._modules.back()._defines.emplace_back( "NEED_TEXTURE_DATA_ALL_STAGES", true );
        MaterialTestAccess::AppendTextureDefines( material, extraDefineProgram, false, false );
        CHECK_FALSE( declaresNormalMap( extraDefineProgram ) );
        CHECK( MaterialTestAccess::FallbackSlots( extraDefineProgram ) == 0u );
    }

    TEST_CASE( "Standard display materials select TBN and mesh relief independently", "[materials][shader][parallax]" )
    {
        platformInitRunListener::PlatformInit();
        const platformInitRunListener::LocalizationScope localization{};
        Application      app;
        Kernel           kernel{ EngineCommandLine{}, app };

        PlatformContext& context = kernel.platformContext();
        SCOPE_EXIT
        {
            Attorney::KernelTestAccess::ReleaseUninitializedManagers( kernel );
            context.terminate();
        };
        Attorney::GFXDeviceTestAccess::InitializeShaderQueue( context.gfx() );
        TaskPool& loader = context.taskPool( TaskPoolType::ASSET_LOADER );
        REQUIRE( loader.init( 1u ) );
        SCOPE_EXIT
        {
            loader.shutdown();
        };
        InitConditionalWait( context );
        ResourceCache::Init( RenderAPI::None, context );
        SCOPE_EXIT
        {
            ResourceCache::Stop();
        };

        Handle<Material> handle = CreateResource( ResourceDescriptor<Material>{ "shared-compute-tbn-extra-define-test" } );
        SCOPE_EXIT
        {
            DestroyResource( handle );
        };
        REQUIRE( handle != INVALID_HANDLE<Material> );
        Material* const material = Get( handle );
        REQUIRE( material != nullptr );
        material->ignoreXMLData( true );
        material->properties().shadingMode( ShadingMode::PBR_MR );
        material->setPipelineLayout( PrimitiveTopology::TRIANGLES, AttributeMap{} );

        const auto hasGlobalDefine = []( const ShaderProgramDescriptor& descriptor, const char* name )
        {
            return std::ranges::any_of( descriptor._globalDefines, [name]( const ModuleDefine& define )
            {
                return define._define == name;
            } );
        };
        const auto declaresNormalMap = [&hasGlobalDefine]( const ShaderProgramDescriptor& descriptor )
        {
            return hasGlobalDefine( descriptor, "USE_NORMALMAP_TEXTURE" );
        };
        const RenderStagePass colourPass{ RenderStage::DISPLAY, RenderPassType::MAIN_PASS };

        SECTION( "Only active display relief changes the cached depth state" )
        {
            SCOPE_EXIT
            {
                MaterialTestAccess::SetTexturePresence( *material, TextureSlot::HEIGHTMAP, false );
            };
            material->properties().bumpMethod( BumpMethod::PARALLAX_OCCLUSION );
            MaterialTestAccess::SetTexturePresence( *material, TextureSlot::HEIGHTMAP, true );
            for ( const bool offset : { false, true } )
            {
                for ( const bool curved : { false, true } )
                {
                    for ( const bool clip : { false, true } )
                    {
                        material->properties().parallaxDepthOffset( offset );
                        material->properties().parallaxClipUV( clip );
                        material->properties().parallaxCurvature( curved );
                        for ( const U8 quality : std::array<U8, 4>{ { 0u, 1u, 2u, 0u } } )
                        {
                            context.config().rendering.parallax.quality = quality;
                            static_cast<void>( material->update( 0u ) );
                            const bool active = quality != 0u && ( offset || clip || curved );
                            CHECK( material->writesReliefDepth( RenderStage::DISPLAY ) == active );
                            CHECK_FALSE( material->writesReliefDepth( RenderStage::REFLECTION ) );
                            const RenderStateBlock state = material->pipelineRenderState( colourPass );
                            CHECK_FALSE( material->getOrCreateRenderStateBlock( colourPass )._depthWriteEnabled );
                            CHECK( state._depthWriteEnabled == active );
                            CHECK( state._zFunc == ( active ? ComparisonFunction::LEQUAL : ComparisonFunction::EQUAL ) );
                            CHECK( state._cullMode == CullMode::BACK );
                            auto descriptor = InputProgram( false, "material.glsl", "" );
                            MaterialTestAccess::ComputeShaderDefines( *material, descriptor, colourPass );
                            CHECK( hasGlobalDefine( descriptor, "ALPHA_TEST_PASS" ) == active );
                            CHECK( hasGlobalDefine( descriptor, "POM_DEPTH_OFFSET" ) == ( active && offset ) );
                            CHECK( hasGlobalDefine( descriptor, "POM_CLIP_UV" ) == ( active && clip ) );
                            CHECK( hasGlobalDefine( descriptor, "POM_CURVATURE" ) == ( active && curved ) );
                        }
                    }
                }
            }
            material->properties().parallaxCurvature( false );
            context.config().rendering.parallax.quality = 2u;
            auto stages = material->baseShaderData();
            stages._colourShaderVertSource = "customVertex";
            material->baseShaderData( stages );
            material->addShaderDefine( ShaderType::VERTEX, "SHARE_NORMAL_MAP_SLOT" );
            material->properties().parallaxDepthOffset( false );
            static_cast<void>( material->update( 0u ) );
            CHECK( material->writesReliefDepth( RenderStage::DISPLAY ) );
            material->properties().parallaxDepthOffset( true );
            material->properties().baseColour( FColour4( 1.f, 1.f, 1.f, 0.5f ) );
            material->properties().alphaTested( false );
            static_cast<void>( material->update( 0u ) );
            REQUIRE( material->hasTransparency() );
            CHECK_FALSE( material->writesReliefDepth( RenderStage::DISPLAY ) );
            material->properties().alphaTested( true );
            static_cast<void>( material->update( 0u ) );
            CHECK( material->writesReliefDepth( RenderStage::DISPLAY ) );
            MaterialTestAccess::SetTexturePresence( *material, TextureSlot::HEIGHTMAP, false );
            material->properties().parallaxClipUV( false );
            static_cast<void>( material->update( 0u ) );
            CHECK_FALSE( material->writesReliefDepth( RenderStage::DISPLAY ) );
            MaterialTestAccess::SetTexturePresence( *material, TextureSlot::HEIGHTMAP, true );
            material->properties().parallaxClipUV( true );
            static_cast<void>( material->update( 0u ) );
            REQUIRE( material->writesReliefDepth( RenderStage::DISPLAY ) );
            material->computeShaderCBK( []( Material*, RenderStagePass ) { return ShaderProgramDescriptor{}; } );
            static_cast<void>( material->update( 0u ) );
            CHECK_FALSE( material->writesReliefDepth( RenderStage::DISPLAY ) );
            return;
        }

        SECTION( "Display passes specialise on screen-space normal readers and parallax quality" )
        {
            auto& rendering = context.config().rendering;
            const bool ssr = rendering.postFX.ssr.enabled;
            const bool ssao = rendering.postFX.ssao.enable;
            const U8 parallax = rendering.parallax.quality;
            SCOPE_EXIT
            {
                rendering.postFX.ssr.enabled = ssr;
                rendering.postFX.ssao.enable = ssao;
                rendering.parallax.quality = parallax;
            };
            const auto defines = [material, &hasGlobalDefine]( const RenderStagePass pass, const char* name )
            {
                ShaderProgramDescriptor descriptor = pass._passType == RenderPassType::PRE_PASS
                                                   ? InputProgram( false, "depthPass.glsl", "PrePass" )
                                                   : InputProgram( false, "material.glsl" );
                MaterialTestAccess::ComputeShaderDefines( *material, descriptor, pass );
                return hasGlobalDefine( descriptor, name );
            };
            const RenderStagePass displayPrePass{ RenderStage::DISPLAY, RenderPassType::PRE_PASS };
            const RenderStagePass reflectionPass{ RenderStage::REFLECTION, RenderPassType::MAIN_PASS };

            rendering.postFX.ssr.enabled = false;
            rendering.postFX.ssao.enable = false;
            rendering.parallax.quality = 0u;
            for ( const char* name : { "SCENE_NORMALS_FORWARD_ONLY", "PARALLAX_OFF" } )
            {
                CHECK( defines( colourPass, name ) );
                CHECK( defines( displayPrePass, name ) );
                CHECK_FALSE( defines( reflectionPass, name ) );
            }

            rendering.postFX.ssr.enabled = true;
            CHECK_FALSE( defines( colourPass, "SCENE_NORMALS_FORWARD_ONLY" ) );
            CHECK_FALSE( defines( displayPrePass, "SCENE_NORMALS_FORWARD_ONLY" ) );
            rendering.postFX.ssr.enabled = false;
            rendering.postFX.ssao.enable = true;
            CHECK_FALSE( defines( colourPass, "SCENE_NORMALS_FORWARD_ONLY" ) );
            CHECK_FALSE( defines( displayPrePass, "SCENE_NORMALS_FORWARD_ONLY" ) );

            rendering.parallax.quality = 1u;
            CHECK_FALSE( defines( colourPass, "PARALLAX_OFF" ) );
            CHECK_FALSE( defines( displayPrePass, "PARALLAX_OFF" ) );

            // Relief leaves the pre-pass only when it is on, SSR and SSAO are off and no cutout depends on it.
            const BumpMethod bump     = material->properties().bumpMethod();
            const bool       filtered = material->properties().specularAntiAliasing();
            SCOPE_EXIT
            {
                material->properties().bumpMethod( bump );
                material->properties().specularAntiAliasing( filtered );
                MaterialTestAccess::SetTexturePresence( *material, TextureSlot::HEIGHTMAP, false );
            };
            const auto skipsPrePass = [&defines, &colourPass, &displayPrePass]()
            {
                const bool skips = defines( displayPrePass, "RELIEF_FORWARD_ONLY" );
                CHECK( defines( colourPass, "RELIEF_FORWARD_ONLY" ) == skips );
                return skips;
            };
            rendering.postFX.ssao.enable = false;
            CHECK_FALSE( skipsPrePass() );
            material->properties().bumpMethod( BumpMethod::PARALLAX_OCCLUSION );
            MaterialTestAccess::SetTexturePresence( *material, TextureSlot::HEIGHTMAP, true );
            CHECK( skipsPrePass() );
            CHECK_FALSE( defines( reflectionPass, "RELIEF_FORWARD_ONLY" ) );
            // The colour pass then owns the roughness, so it must filter it like the pre-pass did.
            for ( const bool filter : { false, true } )
            {
                material->properties().specularAntiAliasing( filter );
                CHECK( defines( colourPass, "USE_SPECULAR_AA" ) == filter );
            }
            rendering.postFX.ssao.enable = true;
            CHECK_FALSE( skipsPrePass() );
            CHECK_FALSE( defines( colourPass, "USE_SPECULAR_AA" ) );
            rendering.postFX.ssao.enable = false;
            rendering.postFX.ssr.enabled = true;
            CHECK_FALSE( skipsPrePass() );
            rendering.postFX.ssr.enabled = false;
            rendering.parallax.quality   = 0u;
            CHECK_FALSE( skipsPrePass() );
            rendering.parallax.quality = 1u;
            CHECK( skipsPrePass() );
            material->properties().baseColour( FColour4( 1.f, 1.f, 1.f, 0.5f ) );
            material->properties().alphaTested( true );
            const U32 updateResult = material->update( 0u );
            DIVIDE_UNUSED( updateResult );
            REQUIRE( material->isAlphaTested() );
            CHECK_FALSE( skipsPrePass() );
            return;
        }

        SECTION( "Height alone enables opted-in display passes and never shadow or reflection passes" )
        {
            SCOPE_EXIT
            {
                MaterialTestAccess::SetTexturePresence( *material, TextureSlot::HEIGHTMAP, false );
            };
            const auto marches = [material, &hasGlobalDefine]( const RenderStagePass pass )
            {
                ShaderProgramDescriptor descriptor = InputProgram( false, "material.glsl" );
                if ( pass._stage == RenderStage::SHADOW )
                {
                    descriptor = InputProgram( false, "depthPass.glsl", "Shadow.VSM" );
                }
                else if ( pass._passType == RenderPassType::PRE_PASS )
                {
                    descriptor = InputProgram( false, "depthPass.glsl", "PrePass" );
                }
                MaterialTestAccess::ComputeShaderDefines( *material, descriptor, pass );
                const bool enabled = hasGlobalDefine( descriptor, "MESH_POM" );
                const bool shadow = enabled && pass._passType != RenderPassType::PRE_PASS &&
                                    material->properties().parallaxSelfShadow();
                CHECK( hasGlobalDefine( descriptor, "SURFACE_RELIEF_SHADOW" ) == shadow );
                if ( enabled )
                {
                    CHECK( hasGlobalDefine( descriptor, "USE_HEIGHTMAP_TEXTURE" ) );
                }
                return enabled;
            };
            material->properties().bumpMethod( BumpMethod::PARALLAX_OCCLUSION );
            CHECK_FALSE( marches( colourPass ) );
            MaterialTestAccess::SetTexturePresence( *material, TextureSlot::HEIGHTMAP, true );
            CHECK( marches( colourPass ) );
            material->properties().parallaxSelfShadow( true );
            CHECK( marches( colourPass ) );
            CHECK( marches( { RenderStage::DISPLAY, RenderPassType::PRE_PASS } ) );
            CHECK_FALSE( marches( { RenderStage::REFLECTION, RenderPassType::MAIN_PASS } ) );
            CHECK_FALSE( marches( { RenderStage::SHADOW, RenderPassType::MAIN_PASS } ) );
            material->properties().bumpMethod( BumpMethod::NORMAL );
            CHECK_FALSE( marches( colourPass ) );
            return;
        }

        SECTION( "Alpha-tested programs cut out once, in the pass that writes their depth" )
        {
            material->properties().alphaTested( true );
            material->properties().baseColour( FColour4( 1.f, 1.f, 1.f, 0.5f ) );
            auto updated = material->update( 0u );
            DIVIDE_UNUSED( updated );
            REQUIRE( material->isAlphaTested() );

            const auto hasFragmentDefine = []( const ShaderProgramDescriptor& descriptor, const std::string_view name )
            {
                return std::ranges::any_of( descriptor._modules, [name]( const ShaderModuleDescriptor& shaderModule )
                {
                    return shaderModule._moduleType == ShaderType::FRAGMENT &&
                           std::ranges::any_of( shaderModule._defines, [name]( const ModuleDefine& define ) { return define._define == name; } );
                } );
            };
            const auto checkDefines = [material, &hasFragmentDefine]( const RenderStage stage, const bool depthPass )
            {
                CAPTURE( stage, depthPass );
                ShaderProgramDescriptor colour = MaterialProgram( "baseVertexShaders.glsl", "material.glsl" );
                MaterialTestAccess::ComputeShaderDefines( *material, colour, { stage, RenderPassType::MAIN_PASS } );
                CHECK( hasFragmentDefine( colour, "ALPHA_TEST_PASS" ) );
                CHECK( hasFragmentDefine( colour, "ALPHA_TEST_DEPTH_READY" ) == depthPass );
                CHECK_FALSE( hasFragmentDefine( colour, "ALPHA_TEST_DEPTH_PASS" ) );
                CHECK_FALSE( hasFragmentDefine( colour, "USE_ALPHA_DISCARD" ) );

                ShaderProgramDescriptor depth = MaterialProgram( "baseVertexShaders.glsl", "depthPass.glsl", "PrePass" );
                MaterialTestAccess::ComputeShaderDefines( *material, depth, { stage, RenderPassType::PRE_PASS } );
                CHECK( hasFragmentDefine( depth, "ALPHA_TEST_DEPTH_PASS" ) == depthPass );
                CHECK_FALSE( hasFragmentDefine( depth, "ALPHA_TEST_DEPTH_READY" ) );
                CHECK_FALSE( hasFragmentDefine( depth, "ALPHA_TEST_PASS" ) );
            };
            checkDefines( RenderStage::DISPLAY, true );
            for ( const RenderStage stage : { RenderStage::REFLECTION, RenderStage::REFRACTION, RenderStage::NODE_PREVIEW } )
            {
                checkDefines( stage, false );
            }

            ShaderProgramDescriptor shadow = MaterialProgram( "baseVertexShaders.glsl", "depthPass.glsl", "Shadow.VSM" );
            MaterialTestAccess::ComputeShaderDefines( *material, shadow, { RenderStage::SHADOW, RenderPassType::MAIN_PASS, 0u, static_cast<RenderStagePass::VariantType>( ShadowType::CSM ) } );
            CHECK( hasFragmentDefine( shadow, "USE_ALPHA_DISCARD" ) );
            CHECK_FALSE( hasFragmentDefine( shadow, "ALPHA_TEST_DEPTH_PASS" ) );
            CHECK_FALSE( hasFragmentDefine( shadow, "ALPHA_TEST_DEPTH_READY" ) );
            return;
        }

        material->addShaderDefine( ShaderType::VERTEX, "SHARE_NORMAL_MAP_SLOT" );
        ShaderProgramDescriptor sharedProgram = MaterialProgram( "customVertex.glsl", "material.glsl" );
        MaterialTestAccess::ComputeShaderDefines( *material, sharedProgram, colourPass );
        CHECK( hasGlobalDefine( sharedProgram, "COMPUTE_TBN" ) );
        CHECK( declaresNormalMap( sharedProgram ) );

        const U8 configuredSamples = context.config().rendering.MSAASamples;
        for ( const U8 samples : { to_U8( 0u ), to_U8( 4u ) } )
        {
            context.config().rendering.MSAASamples = samples;
            ShaderProgramDescriptor sceneNormals = MaterialProgram( "customVertex.glsl", "material.glsl" );
            MaterialTestAccess::ComputeShaderDefines( *material, sceneNormals, colourPass );
            CHECK( hasGlobalDefine( sceneNormals, "SCENE_NORMALS_MSAA" ) == ( samples > 0u ) );
        }
        context.config().rendering.MSAASamples = configuredSamples;

        ShaderProgramDescriptor prePass = MaterialProgram( "customVertex.glsl", "depthPass.glsl", "PrePass" );
        MaterialTestAccess::ComputeShaderDefines( *material,
                                                  prePass,
                                                  { RenderStage::DISPLAY, RenderPassType::PRE_PASS } );
        CHECK( hasGlobalDefine( prePass, "COMPUTE_TBN" ) );
        CHECK( declaresNormalMap( prePass ) );

        ShaderProgramDescriptor shadow = MaterialProgram( "customVertex.glsl", "depthPass.glsl", "Shadow.VSM" );
        const RenderStagePass shadowPass
        {
            RenderStage::SHADOW,
            RenderPassType::MAIN_PASS,
            0u,
            static_cast<RenderStagePass::VariantType>( ShadowType::CSM )
        };
        MaterialTestAccess::ComputeShaderDefines( *material, shadow, shadowPass );
        CHECK_FALSE( hasGlobalDefine( shadow, "COMPUTE_TBN" ) );
        CHECK_FALSE( declaresNormalMap( shadow ) );
        CHECK( MaterialTestAccess::HasCommonInputs( shadow ) );

        // Extra defines are merged before SharesNormalMapSlot, so COMPUTE_TBN and the slot stay in lockstep
        SECTION( "Textures visible to all stages" )
        {
            material->addShaderDefine( ShaderType::FRAGMENT, "NEED_TEXTURE_DATA_ALL_STAGES" );
        }
        SECTION( "Raw fragment text" )
        {
            material->addShaderDefine( ShaderType::FRAGMENT, "#define CUSTOM_INPUT", false );
        }
        ShaderProgramDescriptor extraColourProgram = MaterialProgram( "customVertex.glsl", "material.glsl" );
        MaterialTestAccess::ComputeShaderDefines( *material, extraColourProgram, colourPass );
        CHECK_FALSE( hasGlobalDefine( extraColourProgram, "COMPUTE_TBN" ) );
        CHECK_FALSE( declaresNormalMap( extraColourProgram ) );
        CHECK( MaterialTestAccess::FallbackSlots( extraColourProgram ) == 0u );
    }

    TEST_CASE( "Passes that blend a see-through material keep pixels below its alpha cutoff", "[materials][shader]" )
    {
        platformInitRunListener::PlatformInit();
        const platformInitRunListener::LocalizationScope localization{};
        Application      app;
        Kernel           kernel{ EngineCommandLine{}, app };

        PlatformContext& context = kernel.platformContext();
        SCOPE_EXIT
        {
            Attorney::KernelTestAccess::ReleaseUninitializedManagers( kernel );
            context.terminate();
        };
        Attorney::GFXDeviceTestAccess::InitializeShaderQueue( context.gfx() );
        TaskPool& loader = context.taskPool( TaskPoolType::ASSET_LOADER );
        REQUIRE( loader.init( 1u ) );
        SCOPE_EXIT
        {
            loader.shutdown();
        };
        InitConditionalWait( context );
        ResourceCache::Init( RenderAPI::None, context );
        SCOPE_EXIT
        {
            ResourceCache::Stop();
        };

        Handle<Material> handle = CreateResource( ResourceDescriptor<Material>{ "blend-below-cutoff-test" } );
        SCOPE_EXIT
        {
            DestroyResource( handle );
        };
        REQUIRE( handle != INVALID_HANDLE<Material> );
        Material& material = *Get( handle );
        material.ignoreXMLData( true );
        material.setPipelineLayout( PrimitiveTopology::TRIANGLES, AttributeMap{} );
        material.properties().shadingMode( ShadingMode::PBR_MR );
        material.properties().baseColour( FColour4{ 1.f, 1.f, 1.f, Config::ALPHA_DISCARD_THRESHOLD * 0.5f } );
        auto ret = material.update( 0u );
        DIVIDE_UNUSED( ret );
        REQUIRE( material.hasTransparency() );

        const auto discards = [&material]( const RenderStage stage, const RenderPassType pass )
        {
            ShaderProgramDescriptor program = MaterialProgram( "customVertex.glsl", "material.glsl" );
            MaterialTestAccess::ComputeShaderDefines( material, program, { stage, pass } );
            return std::ranges::any_of( program._modules, []( const ShaderModuleDescriptor& module )
            {
                return std::ranges::any_of( module._defines, []( const ModuleDefine& define ) { return define._define == "USE_ALPHA_DISCARD"; } );
            } );
        };
        CHECK_FALSE( discards( RenderStage::DISPLAY, RenderPassType::OIT_PASS ) );
        CHECK_FALSE( discards( RenderStage::NODE_PREVIEW, RenderPassType::TRANSPARENCY_PASS ) );
        CHECK( discards( RenderStage::DISPLAY, RenderPassType::PRE_PASS ) );
    }

    TEST_CASE( "A material without a normal map packs no bump method", "[materials][shader]" )
    {
        Material material{ ResourceDescriptor<Material>{ "material-bump-pack-test" } };
        SCOPE_EXIT
        {
            MaterialTestAccess::SetTexturePresence( material, TextureSlot::NORMALMAP, false );
        };
        material.properties().bumpMethod( BumpMethod::NORMAL );
        const auto packedBumpMethod = [&material]
        {
            NodeMaterialData data{};
            material.getData( 0u, data );
            return to_U8( data._data.z & 0xFFu );
        };

        // A program that declares the normal map slot for every material must not bump-map the fallback texture
        CHECK( packedBumpMethod() == to_U8( BumpMethod::NONE ) );
        MaterialTestAccess::SetTexturePresence( material, TextureSlot::NORMALMAP, true );
        CHECK( packedBumpMethod() == to_U8( BumpMethod::NORMAL ) );
    }

    TEST_CASE( "Fallback bindings cover every slot a texture-less material program declares", "[materials][descriptors][render_smoke]" )
    {
        Material  material{ ResourceDescriptor<Material>{ "fallback-cover-test" } };
        ImageView fallback{};
        fallback._targetType                  = TextureType::TEXTURE_2D_ARRAY;
        fallback._subRange._layerRange._count = 1u;

        const std::array prototypes
        {
            InputProgram( true, "material.glsl" ),
            InputProgram( true, "depthPass.glsl", "PrePass" ),
            InputProgram( true, "depthPass.glsl", "Shadow.VSM" ),
            InputProgram( true, "material.glsl", "Custom" ),
            MaterialProgram( "baseVertexShaders.glsl", "material.glsl" ),
            MaterialProgram( "baseVertexShaders.glsl", "depthPass.glsl", "PrePass" )
        };
        for ( const ShaderProgramDescriptor& prototype : prototypes )
        {
            const bool prePass    = prototype._modules.back()._variant == "PrePass";
            const bool shadowPass = prototype._modules.back()._variant == "Shadow.VSM";

            ShaderProgramDescriptor descriptor = prototype;
            MaterialTestAccess::AppendTextureDefines( material, descriptor, prePass, shadowPass );
            CAPTURE( prototype._modules.front()._sourceFile, prototype._modules.back()._variant );

            DescriptorSet bindings{};
            MaterialTestAccess::AddFallbackBindings( bindings,
                                                     MaterialTestAccess::FallbackSlots( descriptor ),
                                                     fallback,
                                                     SamplerDescriptor{} );
            for ( const ModuleDefine& define : descriptor._globalDefines )
            {
                for ( U8 slot = 0u; slot < to_U8( TextureSlot::COUNT ); ++slot )
                {
                    if ( define._define == Util::StringFormat( "USE_{}_TEXTURE", Names::textureSlot[slot] ).c_str() )
                    {
                        CAPTURE( define._define.c_str() );
                        const DescriptorSetBinding* binding = FindBinding( bindings, slot );
                        REQUIRE( binding != nullptr );
                        CHECK( binding->_shaderStageVisibility == to_base( ShaderStageVisibility::FRAGMENT ) );
                    }
                }
            }
        }
    }

    TEST_CASE( "Custom material programs retain presence-specific texture defines", "[materials][shader][render_smoke]" )
    {
        Material material{ ResourceDescriptor<Material>{ "custom-input-test" } };
        SCOPE_EXIT
        {
            MaterialTestAccess::SetTexturePresence( material, TextureSlot::UNIT0, false );
            MaterialTestAccess::SetTexturePresence( material, TextureSlot::OPACITY, false );
        };

        for ( const ShaderProgramDescriptor& prototype : {
                  MaterialProgram( "terrainTess.glsl", "terrainTess.glsl" ),
                  MaterialProgram( "baseVertexShaders.glsl", "material.glsl", "Custom" ),
                  MaterialProgram( "baseVertexShaders.glsl", "depthPass.glsl", "LineariseDepthBuffer" ) } )
        {
            ShaderProgramDescriptor missing = prototype;
            MaterialTestAccess::AppendTextureDefines( material, missing, false, false );
            CHECK_FALSE( MaterialTestAccess::HasCommonInputs( missing ) );
            MaterialTestAccess::SetTexturePresence( material, TextureSlot::UNIT0, true );
            ShaderProgramDescriptor present = prototype;
            MaterialTestAccess::AppendTextureDefines( material, present, false, false );
            CHECK_FALSE( MaterialTestAccess::HasCommonInputs( present ) );
            CHECK( GetHash( present ) != GetHash( missing ) );
            MaterialTestAccess::SetTexturePresence( material, TextureSlot::UNIT0, false );
        }

        ShaderProgramDescriptor multistage = MaterialProgram( "baseVertexShaders.glsl", "material.glsl" );
        ShaderModuleDescriptor geometry{};
        geometry._moduleType = ShaderType::GEOMETRY;
        geometry._sourceFile = "custom.glsl";
        multistage._modules.push_back( geometry );
        MaterialTestAccess::AppendTextureDefines( material, multistage, false, false );
        CHECK_FALSE( MaterialTestAccess::HasCommonInputs( multistage ) );
        CHECK( multistage._globalDefines.empty() );

        material.properties().texturesInFragmentStageOnly( false );
        ShaderProgramDescriptor allStages = MaterialProgram( "baseVertexShaders.glsl", "material.glsl" );
        allStages._globalDefines.emplace_back( "NEED_TEXTURE_DATA_ALL_STAGES", true );
        MaterialTestAccess::AppendTextureDefines( material, allStages, false, false );
        CHECK_FALSE( MaterialTestAccess::HasCommonInputs( allStages ) );
        CHECK( allStages._globalDefines.size() == 1u );

        material.properties().texturesInFragmentStageOnly( true );
        ShaderProgramDescriptor customDefine = MaterialProgram( "baseVertexShaders.glsl", "material.glsl" );
        customDefine._modules.front()._defines.emplace_back( "NEED_TEXTURE_DATA_ALL_STAGES", true );
        MaterialTestAccess::AppendTextureDefines( material, customDefine, false, false );
        CHECK_FALSE( MaterialTestAccess::HasCommonInputs( customDefine ) );
        CHECK( customDefine._globalDefines.empty() );

        ShaderProgramDescriptor valueDefine = MaterialProgram( "baseVertexShaders.glsl", "material.glsl" );
        valueDefine._modules.front()._defines.emplace_back( "NEED_TEXTURE_DATA_ALL_STAGES 1", true );
        MaterialTestAccess::AppendTextureDefines( material, valueDefine, false, false );
        CHECK_FALSE( MaterialTestAccess::HasCommonInputs( valueDefine ) );
        CHECK( valueDefine._globalDefines.empty() );

        ShaderProgramDescriptor rawDefine = MaterialProgram( "baseVertexShaders.glsl", "material.glsl" );
        rawDefine._modules.front()._defines.emplace_back( "#define NEED_TEXTURE_DATA_ALL_STAGES", false );
        MaterialTestAccess::AppendTextureDefines( material, rawDefine, false, false );
        CHECK_FALSE( MaterialTestAccess::HasCommonInputs( rawDefine ) );
        CHECK( rawDefine._globalDefines.empty() );

        ShaderProgramDescriptor vertexOnly = MaterialProgram( "baseVertexShaders.glsl", "material.glsl" );
        vertexOnly._modules.pop_back();
        MaterialTestAccess::AppendTextureDefines( material, vertexOnly, false, false );
        CHECK_FALSE( MaterialTestAccess::HasCommonInputs( vertexOnly ) );
        CHECK( vertexOnly._globalDefines.empty() );
    }

    TEST_CASE( "Missing common material bindings replace previous draw slots", "[materials][descriptors][render_smoke]" )
    {
        ImageView previous{};
        previous._targetType = TextureType::TEXTURE_CUBE_MAP;
        ImageView current{};
        current._targetType = TextureType::TEXTURE_2D_ARRAY;
        current._subRange._layerRange._count = 4u;
        ImageView fallback{};
        fallback._targetType = TextureType::TEXTURE_2D_ARRAY;
        fallback._subRange._layerRange._count = 1u;
        const SamplerDescriptor sampler{};

        DescriptorSet prior{};
        Set( AddBinding( prior, PerDrawSlot::TEX_0, ShaderStageVisibility::FRAGMENT )._data, previous, sampler );
        Set( AddBinding( prior, PerDrawSlot::TEX_1, ShaderStageVisibility::FRAGMENT )._data, previous, sampler );
        GFXDevice::GFXDescriptorSet merged{};
        merged.update( DescriptorSetUsage::PER_DRAW, prior );

        DescriptorSet next{};
        Set( AddBinding( next, PerDrawSlot::TEX_0, ShaderStageVisibility::FRAGMENT )._data, current, sampler );
        MaterialTestAccess::AddCommonBindings( next, fallback, sampler );
        MaterialTestAccess::AddCommonBindings( next, fallback, sampler );
        REQUIRE( next._bindingCount == 2u );
        merged.update( DescriptorSetUsage::PER_DRAW, next );

        const DescriptorSetBinding* albedo = FindBinding( merged.impl(), 0u );
        const DescriptorSetBinding* opacity = FindBinding( merged.impl(), 1u );
        REQUIRE( albedo != nullptr );
        REQUIRE( opacity != nullptr );
        CHECK( albedo->_data._type == DescriptorSetBindingType::COMBINED_IMAGE_SAMPLER );
        CHECK( opacity->_data._type == DescriptorSetBindingType::COMBINED_IMAGE_SAMPLER );
        CHECK( albedo->_data._sampledImage._image == current );
        CHECK( opacity->_data._sampledImage._image == fallback );

        DescriptorSet noTextures{};
        MaterialTestAccess::AddCommonBindings( noTextures, fallback, sampler );
        merged.update( DescriptorSetUsage::PER_DRAW, noTextures );
        albedo = FindBinding( merged.impl(), 0u );
        opacity = FindBinding( merged.impl(), 1u );
        REQUIRE( albedo != nullptr );
        REQUIRE( opacity != nullptr );
        CHECK( albedo->_data._sampledImage._image == fallback );
        CHECK( opacity->_data._sampledImage._image == fallback );
    }

    TEST_CASE( "Material descriptor copies replace old output and update visibility", "[materials][descriptors][render_smoke]" )
    {
        Material material{ ResourceDescriptor<Material>{ "descriptor-copy-test" } };
        const RenderStagePass pass{ RenderStage::DISPLAY, RenderPassType::MAIN_PASS };
        const ShaderProgramDescriptor custom{};
        DescriptorSet result{};
        ImageView placeholder{};
        placeholder._targetType = TextureType::TEXTURE_2D_ARRAY;
        const SamplerDescriptor sampler{};
        Set( AddBinding( result, PerDrawSlot::TEX_0, ShaderStageVisibility::FRAGMENT )._data, placeholder, sampler );
        REQUIRE( material.getDescriptorSet( pass, custom, result ) );
        CHECK( result._bindingCount == 0u );

        DescriptorSet& cached = MaterialTestAccess::CachedMainDescriptor( material );
        Set( AddBinding( cached, PerDrawSlot::TEX_4, ShaderStageVisibility::FRAGMENT )._data, placeholder, sampler );
        REQUIRE( material.getDescriptorSet( pass, custom, result ) );
        REQUIRE( result._bindingCount == 1u );
        CHECK( result._bindings[0]._shaderStageVisibility == to_base( ShaderStageVisibility::FRAGMENT ) );
        material.properties().texturesInFragmentStageOnly( false );
        REQUIRE( material.getDescriptorSet( pass, custom, result ) );
        CHECK( result._bindings[0]._shaderStageVisibility == to_base( ShaderStageVisibility::ALL_DRAW ) );
        material.properties().baseColour( FColour4( 1.f, 1.f, 1.f, 0.5f ) );
        auto ret = material.update( 0u );
        DIVIDE_UNUSED( ret );
        CHECK( cached._bindingCount == 0u );
    }

    TEST_CASE( "Material binding revisions are shared and survive invalidation", "[materials][bindings][render_smoke]" )
    {
        Material material{ ResourceDescriptor<Material>{ "binding-revision-test" } };
        const RenderStagePass pass{ RenderStage::DISPLAY, RenderPassType::MAIN_PASS };
        const ShaderProgramDescriptor custom{};
        ResourceBindingHandle current;
        REQUIRE( material.refreshResourceBindings( pass, custom, current ) );
        const auto initial = current;
        REQUIRE( initial != nullptr );
        CHECK( material.refreshResourceBindings( pass, custom, current ) );
        CHECK( initial == current );
        CHECK( current.use_count() == 3u );
        CHECK( initial->_bindings._bindingCount == 0u );
        material.properties().roughness( 0.3f );
        CHECK( material.refreshResourceBindings( pass, custom, current ) );
        CHECK( initial == current );
        SamplerDescriptor sampler{};
        sampler._lod._bias = 0.5f;
        CHECK( material.setSampler( TextureSlot::UNIT0, sampler ) );
        CHECK( material.refreshResourceBindings( pass, custom, current ) );
        const auto changed = current;
        REQUIRE( changed != nullptr );
        CHECK( changed != initial );
        CHECK( changed->_revision != initial->_revision );
        CHECK( material.setSampler( TextureSlot::UNIT0, sampler ) );
        CHECK( material.refreshResourceBindings( pass, custom, current ) );
        CHECK( changed == current );
        CHECK( initial->_bindings._bindingCount == 0u );
        material.properties().texturesInFragmentStageOnly( false );
        CHECK( material.refreshResourceBindings( pass, custom, current ) );
        CHECK( changed != current );
        material.setTextureOperation( TextureSlot::UNIT0, TextureOperation::REPLACE );
        CHECK( material.refreshResourceBindings( pass, custom, current ) );
        CHECK( changed != current );
    }

    TEST_CASE( "Packages on other threads pick up every material binding change", "[materials][bindings][threading]" )
    {
        constexpr U32 ROUND_COUNT  = 200u;
        constexpr U32 THREAD_COUNT = 4u;

        const RenderStagePass pass{ RenderStage::DISPLAY, RenderPassType::MAIN_PASS };
        const ShaderProgramDescriptor custom{};
        const U64 liveBefore = GetResourceBindingStorageStats()._live;
        {
            Material material{ ResourceDescriptor<Material>{ "binding-threads-test" } };
            std::array<const ResourceBindingSet*, THREAD_COUNT> held{};
            std::atomic<U32> changedRounds{ 0u };
            std::atomic<U32> arrivals{ 0u };
            std::atomic<U32> failures{ 0u };
            std::array<std::thread, THREAD_COUNT> threads;
            for ( U32 i = 0u; i < THREAD_COUNT; ++i )
            {
                threads[i] = std::thread( [&material, &pass, &custom, &changedRounds, &arrivals, &failures, &record = held[i]]()
                {
                    ResourceBindingHandle package;
                    for ( U32 round = 1u; round <= ROUND_COUNT; ++round )
                    {
                        // Keep refreshing while the material changes
                        while ( changedRounds.load( std::memory_order_acquire ) < round )
                        {
                            failures.fetch_add( material.refreshResourceBindings( pass, custom, package ) ? 0u : 1u );
                            std::this_thread::yield();
                        }
                        failures.fetch_add( material.refreshResourceBindings( pass, custom, package ) ? 0u : 1u );
                        record = package.get();
                        arrivals.fetch_add( 1u, std::memory_order_release );
                    }
                } );
            }

            U32 staleRecords = 0u;
            SamplerDescriptor sampler{};
            ResourceBindingHandle current;
            for ( U32 round = 1u; round <= ROUND_COUNT; ++round )
            {
                // Holding on to the previous record keeps its address from being used again
                failures.fetch_add( material.refreshResourceBindings( pass, custom, current ) ? 0u : 1u );
                const ResourceBindingHandle previous = current;
                sampler._lod._bias = to_F32( round );
                failures.fetch_add( material.setSampler( TextureSlot::UNIT0, sampler ) ? 0u : 1u );
                changedRounds.store( round, std::memory_order_release );
                while ( arrivals.load( std::memory_order_acquire ) < round * THREAD_COUNT )
                {
                    std::this_thread::yield();
                }
                failures.fetch_add( material.refreshResourceBindings( pass, custom, current ) ? 0u : 1u );
                staleRecords += current == previous ? 1u : 0u;
                for ( const ResourceBindingSet* record : held )
                {
                    staleRecords += record != current.get() ? 1u : 0u;
                }
            }
            for ( std::thread& thread : threads )
            {
                thread.join();
            }
            CHECK( failures.load() == 0u );
            CHECK( staleRecords == 0u );
        }
        CHECK( GetResourceBindingStorageStats()._live == liveBefore );
    }

    TEST_CASE( "Material shader changes invalidate descriptor and binding caches", "[materials][bindings][shader]" )
    {
        Material material{ ResourceDescriptor<Material>{ "shader-binding-invalidation-test" } };
        auto ret = material.update( 0u );
        DIVIDE_UNUSED( ret );

        const RenderStagePass pass{ RenderStage::DISPLAY, RenderPassType::MAIN_PASS };
        const ShaderProgramDescriptor custom{};
        DescriptorSet& cachedDescriptor = MaterialTestAccess::CachedMainDescriptor( material );
        ImageView placeholder{};
        placeholder._targetType = TextureType::TEXTURE_2D_ARRAY;
        Set( AddBinding( cachedDescriptor, PerDrawSlot::TEX_4, ShaderStageVisibility::FRAGMENT )._data, placeholder, SamplerDescriptor{} );

        ResourceBindingHandle initialBindings;
        REQUIRE( material.refreshResourceBindings( pass, custom, initialBindings ) );
        REQUIRE( initialBindings != nullptr );
        const ResourceBindingHandle previousBindings = initialBindings;

        material.properties().shadingMode( ShadingMode::PBR_SG );
        ret = material.update( 0u );
        CHECK( ( ret & to_base( MaterialUpdateResult::NEW_SHADER ) ) != 0u );
        CHECK( cachedDescriptor._bindingCount == 0u );

        ResourceBindingHandle updatedBindings;
        REQUIRE( material.refreshResourceBindings( pass, custom, updatedBindings ) );
        CHECK( updatedBindings != previousBindings );
        CHECK( updatedBindings->_revision != previousBindings->_revision );
    }

    TEST_CASE( "Failed material binding refresh releases the package revision", "[materials][bindings]" )
    {
        platformInitRunListener::PlatformInit();
        const platformInitRunListener::LocalizationScope localization{};
        REQUIRE( Texture::DefaultTexture2DArray() == INVALID_HANDLE<Texture> );
        const U64 liveBefore = GetResourceBindingStorageStats()._live;
        Material material{ ResourceDescriptor<Material>{ "binding-refresh-failure-test" } };
        const RenderStagePass pass{ RenderStage::DISPLAY, RenderPassType::MAIN_PASS };
        auto common = MaterialProgram( "baseVertexShaders.glsl", "material.glsl" );
        MaterialTestAccess::AppendTextureDefines( material, common, false, false );
        REQUIRE( MaterialTestAccess::HasCommonInputs( common ) );
        auto current = CreateResourceBindings( DescriptorSet{}, {} );
        REQUIRE( current != nullptr );
        CHECK_FALSE( material.refreshResourceBindings( pass, common, current ) );
        CHECK( current == nullptr );
        CHECK( GetResourceBindingStorageStats()._live == liveBefore );
    }

    TEST_CASE( "Binding handles transfer and release pooled ownership", "[materials][bindings][render_smoke]" )
    {
        const U64 liveBefore = GetResourceBindingStorageStats()._live;
        ResourceBindingHandle empty;
        CHECK( empty == nullptr );
        CHECK_FALSE( empty );
        CHECK( empty.use_count() == 0u );
        empty.reset();

        auto record = CreateResourceBindings( DescriptorSet{}, {} );
        REQUIRE( record != nullptr );
        CHECK( record.use_count() == 1u );
        CHECK( GetResourceBindingStorageStats()._live == liveBefore + 1u );
        const auto* address = record.get();
        CHECK( &*record == address );
        ResourceBindingHandle copy = record;
        CHECK( copy.use_count() == 2u );
        auto& alias = copy;
        copy = alias;
        copy = MOV( alias );
        CHECK( copy.get() == address );
        CHECK( copy.use_count() == 2u );
        empty = copy;
        CHECK( copy.use_count() == 3u );
        empty = MOV( copy );
        CHECK( copy == nullptr );
        CHECK( empty.use_count() == 2u );
        ResourceBindingHandle moved = MOV( empty );
        CHECK( empty == nullptr );
        record.reset();
        CHECK( moved.use_count() == 1u );
        const U64 revision = moved->_revision;
        moved = nullptr;
        CHECK( GetResourceBindingStorageStats()._live == liveBefore );
        auto recycled = CreateResourceBindings( DescriptorSet{}, {} );
        REQUIRE( recycled != nullptr );
        CHECK( recycled->_revision > revision );
        CHECK( recycled.use_count() == 1u );
        recycled = empty;
        CHECK( recycled == nullptr );
        CHECK( GetResourceBindingStorageStats()._live == liveBefore );
    }

    TEST_CASE( "Independent binding handles release safely across threads", "[materials][bindings][threading]" )
    {
        const U64 liveBefore = GetResourceBindingStorageStats()._live;
        auto record = CreateResourceBindings( DescriptorSet{}, {} );
        REQUIRE( record != nullptr );
        const U64 revision = record->_revision;
        std::atomic<bool> ready{ false }, valid{ true };
        std::array<std::thread, 4u> workers;
        for ( auto& worker : workers )
        {
            worker = std::thread( [owned = record, revision, &ready, &valid]() mutable
            {
                while ( !ready.load( std::memory_order_acquire ) )
                {
                    std::this_thread::yield();
                }
                for ( U32 i = 0u; i < 10000u; ++i )
                {
                    auto copy = owned;
                    ResourceBindingHandle moved = MOV( copy );
                    if ( moved->_revision != revision )
                    {
                        valid.store( false, std::memory_order_relaxed );
                    }
                }
                owned.reset();
            } );
        }
        record.reset();
        ready.store( true, std::memory_order_release );
        for ( auto& worker : workers )
        {
            worker.join();
        }
        CHECK( valid.load( std::memory_order_relaxed ) );
        CHECK( GetResourceBindingStorageStats()._live == liveBefore );
    }

#if DVD_ALLOCATION_TRACKING
    TEST_CASE( "Warm empty binding publication and material refresh allocate no heap memory", "[materials][bindings][mid_frame_alloc]" )
    {
        Attorney::AllocationTrackerTest::ResetSession();
        SCOPE_EXIT { Attorney::AllocationTrackerTest::ResetSession(); };
        Material material{ ResourceDescriptor<Material>{ "binding-allocation-test" } };
        const RenderStagePass pass{ RenderStage::DISPLAY, RenderPassType::MAIN_PASS };
        const ShaderProgramDescriptor custom{};
        ResourceBindingHandle current;
        REQUIRE( material.refreshResourceBindings( pass, custom, current ) );
        auto warm = CreateResourceBindings( DescriptorSet{}, {} );
        REQUIRE( warm != nullptr );
        warm.reset();
        REQUIRE( Attorney::AllocationTrackerTest::BeginMidFrameTracking() != 0u );
        bool refreshed = true;
        for ( U32 i = 0u; i < 1024u; ++i )
        {
            auto record = CreateResourceBindings( DescriptorSet{}, {} );
            auto copy = record;
            ResourceBindingHandle moved = MOV( copy );
            refreshed &= material.refreshResourceBindings( pass, custom, current );
        }
        Attorney::AllocationTrackerTest::SuspendMidFrameTracking();
        {
            Attorney::AllocationTrackerTest::ScopedPresentationResume present{};
        }
        const auto snapshot = Attorney::AllocationTrackerTest::EndMidFrameTracking( true, 1u );
        CHECK( refreshed );
        CHECK( snapshot._valid );
        CHECK( snapshot._disallowed._count == 0u );
        CHECK( std::ranges::all_of( snapshot._allowed, []( const auto& bucket ) { return bucket._count == 0u; } ) );
    }
#endif

    TEST_CASE( "Immutable bindings retain generation-checked texture resources", "[materials][bindings][resources][render_smoke]" )
    {
        platformInitRunListener::PlatformInit();
        const platformInitRunListener::LocalizationScope localization{};
        const auto suffix = std::chrono::steady_clock::now().time_since_epoch().count();
        const auto directory = getTemporaryDirectory().fileSystemPath() / ("divide-binding-fixture-" + std::to_string( suffix ));
        const auto editorDirectory = directory / "Editor";
        REQUIRE( createDirectory( ResourcePath{ editorDirectory } ) == FileError::NONE );
        const ResourcePath previousXML = Paths::g_xmlDataLocation;
        Paths::g_xmlDataLocation = ResourcePath{ directory.string() };
        SCOPE_EXIT
        {
            Paths::g_xmlDataLocation = previousXML;
            const FileError removeError = removeDirectory( ResourcePath{ directory } );
            DIVIDE_UNUSED( removeError );
        };
        Application app;
        Kernel kernel{ EngineCommandLine{}, app };
        PlatformContext& context = kernel.platformContext();
        SCOPE_EXIT
        {
            Attorney::KernelTestAccess::ReleaseUninitializedManagers( kernel );
            context.terminate();
        };
        TaskPool& loader = context.taskPool( TaskPoolType::ASSET_LOADER );
        REQUIRE( loader.init( 1u ) );
        SCOPE_EXIT { loader.shutdown(); };
        InitConditionalWait( context );
        ResourceCache::Init( RenderAPI::None, context );
        SCOPE_EXIT { ResourceCache::Stop(); };
        ResourceDescriptor<Texture> descriptor{ "retained-binding-texture" };
        descriptor.waitForReady( true );
        Handle<Texture> texture = CreateResource( descriptor );
        SCOPE_EXIT { DestroyResource( texture ); };
        REQUIRE( texture != INVALID_HANDLE<Texture> );
        const Handle<Texture> original = texture;
        REQUIRE( ResourceCache::Inspect( original )._state == ResourceState::RES_LOADED );
        DescriptorSet bindings{};
        Set( AddBinding( bindings, PerDrawSlot::TEX_0, ShaderStageVisibility::FRAGMENT )._data, texture, SamplerDescriptor{} );
        const std::array retained{ texture };
        ResourceBindingHandle record = CreateResourceBindings( bindings, retained );
        REQUIRE( record != nullptr );
        DestroyResource( texture );
        ResourceCache::OnFrameStart();
        CHECK( ResourceCache::Inspect( original )._state == ResourceState::RES_LOADED );
        auto finalOwner = record;
        record.reset();
        ResourceCache::OnFrameStart();
        CHECK( ResourceCache::Inspect( original )._state == ResourceState::RES_LOADED );
        std::thread releaseWorker( [owned = MOV( finalOwner )]() mutable { owned.reset(); } );
        releaseWorker.join();
        ResourceCache::OnFrameStart();
        CHECK( ResourceCache::Inspect( original )._state == ResourceState::RES_UNKNOWN );
        const std::array stale{ original };
        CHECK( CreateResourceBindings( bindings, stale ) == nullptr );
    }

    TEST_CASE( "The texture sort key of a material follows its albedo texture", "[materials][texture][resources]" )
    {
        platformInitRunListener::PlatformInit();
        const platformInitRunListener::LocalizationScope localization{};
        const auto suffix = std::chrono::steady_clock::now().time_since_epoch().count();
        const ResourcePath directory{ getTemporaryDirectory().fileSystemPath() / ("divide-sort-key-" + std::to_string( suffix )) };
        REQUIRE( createDirectory( directory / "Editor" ) == FileError::NONE );
        const ResourcePath previousXML = Paths::g_xmlDataLocation;
        Paths::g_xmlDataLocation = directory;
        SCOPE_EXIT
        {
            Paths::g_xmlDataLocation = previousXML;
            const FileError removeError = removeDirectory( directory );
            DIVIDE_UNUSED( removeError );
        };
        Application app;
        Kernel kernel{ EngineCommandLine{}, app };
        PlatformContext& context = kernel.platformContext();
        SCOPE_EXIT
        {
            Attorney::KernelTestAccess::ReleaseUninitializedManagers( kernel );
            context.terminate();
        };
        TaskPool& loader = context.taskPool( TaskPoolType::ASSET_LOADER );
        REQUIRE( loader.init( 1u ) );
        SCOPE_EXIT { loader.shutdown(); };
        InitConditionalWait( context );
        ResourceCache::Init( RenderAPI::None, context );
        SCOPE_EXIT { ResourceCache::Stop(); };

        Material material{ ResourceDescriptor<Material>{ "sort-key-material" } };
        SCOPE_EXIT
        {
            material.setTexture( TextureSlot::UNIT0, INVALID_HANDLE<Texture>, {}, TextureOperation::NONE );
            material.setTexture( TextureSlot::SPECULAR, INVALID_HANDLE<Texture>, {}, TextureOperation::NONE );
        };
        const auto setTexture = [&material]( const TextureSlot slot, const std::string_view name )
        {
            ResourceDescriptor<Texture> descriptor{ name };
            descriptor.waitForReady( true );
            const Handle<Texture> texture = CreateResource( descriptor );
            REQUIRE( material.setTexture( slot, texture, {}, TextureOperation::NONE ) );
            return Get( texture )->getGUID();
        };

        const I64 withoutTexture = Attorney::MaterialTestAccess::TextureSortKey( material );
        const I64 first          = setTexture( TextureSlot::UNIT0, "sort-key-first" );
        CHECK( first != withoutTexture );
        CHECK( Attorney::MaterialTestAccess::TextureSortKey( material ) == first );

        const I64 otherSlot = setTexture( TextureSlot::SPECULAR, "sort-key-specular" );
        CHECK( otherSlot != first );
        CHECK( Attorney::MaterialTestAccess::TextureSortKey( material ) == first );

        const I64 second = setTexture( TextureSlot::UNIT0, "sort-key-second" );
        CHECK( second != first );
        CHECK( Attorney::MaterialTestAccess::TextureSortKey( material ) == second );

        REQUIRE( material.setTexture( TextureSlot::UNIT0, INVALID_HANDLE<Texture>, {}, TextureOperation::NONE ) );
        CHECK( Attorney::MaterialTestAccess::TextureSortKey( material ) == withoutTexture );
    }

    TEST_CASE( "A material can bind an array with incompatible layers and reject a stale replacement", "[materials][texture][resources]" )
    {
        platformInitRunListener::PlatformInit();
        const platformInitRunListener::LocalizationScope localization{};
        const auto suffix = std::chrono::steady_clock::now().time_since_epoch().count();
        const ResourcePath directory{ getTemporaryDirectory().fileSystemPath() / ("divide-array-" + std::to_string( suffix )) };
        REQUIRE( createDirectory( directory / "Editor" ) == FileError::NONE );
        const ResourcePath previousXML = Paths::g_xmlDataLocation;
        Paths::g_xmlDataLocation = directory;
        SCOPE_EXIT
        {
            Paths::g_xmlDataLocation = previousXML;
            const FileError removeError = removeDirectory( directory );
            DIVIDE_UNUSED( removeError );
        };
        Application app;
        Kernel kernel{ EngineCommandLine{}, app };
        PlatformContext& context = kernel.platformContext();
        SCOPE_EXIT
        {
            Attorney::KernelTestAccess::ReleaseUninitializedManagers( kernel );
            context.terminate();
        };
        TaskPool& loader = context.taskPool( TaskPoolType::ASSET_LOADER );
        REQUIRE( loader.init( 1u ) );
        SCOPE_EXIT { loader.shutdown(); };
        InitConditionalWait( context );
        ResourceCache::Init( RenderAPI::None, context );
        SCOPE_EXIT { ResourceCache::Stop(); };

        // Sub-block images go through the raw loader without a DDS conversion task.
        constexpr std::string_view large = "P5\n2 2\n255\nABCD";
        constexpr std::string_view small = "P5\n1 1\n255\nA";
        REQUIRE( writeFile( directory, "large.pgm", large.data(), large.size(), FileType::BINARY ) == FileError::NONE );
        REQUIRE( writeFile( directory, "small.pgm", small.data(), small.size(), FileType::BINARY ) == FileError::NONE );
        // XML must preserve the authored operation when populating an empty slot.
        {
            XML::Document input;
            const XML::Node node = input.root().appendChild( "Material" );
            node.appendChild( "version" ).setValue( 1u );
            const XML::Node slotNode = node.appendChild( "texture" ).appendChild( "UNIT0" );
            slotNode.appendChild( "path" ).setText( directory.fileSystemPath().string() );
            slotNode.appendChild( "name" ).setText( "large.pgm" );
            slotNode.appendChild( "usage" ).setText( "REPLACE" );
            Material loaded{ ResourceDescriptor<Material>{ "empty-slot-xml" } };
            SCOPE_EXIT { loaded.setTexture( TextureSlot::UNIT0, INVALID_HANDLE<Texture>, {}, TextureOperation::NONE ); };
            loaded.loadFromXML( node );
            REQUIRE( loaded.getTexture( TextureSlot::UNIT0 ) != INVALID_HANDLE<Texture> );
            XML::Document saved;
            const XML::Node output = saved.root().appendChild( "Material" );
            loaded.saveToXML( output );
            CHECK( output.child( "texture" ).child( "UNIT0" ).child( "usage" ).text() == "REPLACE" );
        }

        // Changing only the bump method must re-evaluate the profile of an already bound file.
        {
            XML::Document input;
            const XML::Node node = input.root().appendChild( "Material" );
            node.appendChild( "version" ).setValue( 1u );
            const XML::Node method = node.appendChild( "bumpMethod" );
            node.appendChild( "parallaxFactor" ).setValue( 0.0625f );
            node.appendChild( "parallaxSelfShadow" ).setValue( true );
            node.appendChild( "parallaxDepthOffset" ).setValue( true );
            node.appendChild( "parallaxClipUV" ).setValue( true );
            node.appendChild( "parallaxCurvature" ).setValue( true );
            const XML::Node height = node.appendChild( "texture" ).appendChild( "HEIGHTMAP" );
            height.appendChild( "path" ).setText( directory.fileSystemPath().string() );
            height.appendChild( "name" ).setText( "large.pgm" );
            height.appendChild( "srgb" ).setValue( true );
            for ( const auto mode : { BumpMethod::PARALLAX, BumpMethod::PARALLAX_OCCLUSION } )
            {
                Material loaded{ ResourceDescriptor<Material>{ "height-profile-xml" } };
                constexpr TextureSlot slot = TextureSlot::HEIGHTMAP;
                SCOPE_EXIT { loaded.setTexture( slot, INVALID_HANDLE<Texture>, {}, TextureOperation::NONE ); };
                method.setText( "NONE" );
                loaded.loadFromXML( node );
                REQUIRE( loaded.getTexture( slot ) != INVALID_HANDLE<Texture> );
                CHECK( Get( loaded.getTexture( slot ) )->descriptor()._textureOptions._outputFormat == ImageTools::ImageOutputFormat::AUTO );
                method.setText( TypeUtil::BumpMethodToString( mode ) );
                loaded.loadFromXML( node );
                REQUIRE( loaded.getTexture( slot ) != INVALID_HANDLE<Texture> );
                CHECK( loaded.properties().parallaxSelfShadow() );
                XML::Document saved;
                const XML::Node output = saved.root().appendChild( "Material" );
                loaded.saveToXML( output );
                CHECK( output.child( "parallaxFactor" ).value<F32>( 0.f ) == 0.0625f );
                CHECK( output.child( "parallaxSelfShadow" ).value<bool>( false ) );
                CHECK( output.child( "parallaxDepthOffset" ).value<bool>( false ) );
                CHECK( output.child( "parallaxClipUV" ).value<bool>( false ) );
                CHECK( output.child( "parallaxCurvature" ).value<bool>( false ) );
                const TextureDescriptor& desc = Get( loaded.getTexture( slot ) )->descriptor();
                CHECK( desc._packing == GFXImagePacking::NORMALIZED );
                CHECK( desc._textureOptions._outputFormat == ImageTools::ImageOutputFormat::BC4 );
                method.setText( "NONE" );
                loaded.loadFromXML( node );
                REQUIRE( loaded.getTexture( slot ) != INVALID_HANDLE<Texture> );
                CHECK( Get( loaded.getTexture( slot ) )->descriptor()._packing == GFXImagePacking::NORMALIZED_SRGB );
            }
        }

        ResourceDescriptor<Texture> descriptor{ "terrain-helpers" };
        descriptor.assetLocation( directory );
        const bool incompatible = GENERATE( false, true );
        descriptor.assetName( incompatible ? "large.pgm,large.pgm,small.pgm,large.pgm" : "large.pgm,large.pgm,large.pgm,large.pgm" );
        descriptor._propertyDescriptor._texType = TextureType::TEXTURE_2D_ARRAY;
        descriptor._propertyDescriptor._textureOptions._alphaChannelTransparency = false;

        Material material{ ResourceDescriptor<Material>{ "array-material" } };
        constexpr TextureSlot slot = TextureSlot::SPECULAR;
        REQUIRE( material.setTexture( slot, descriptor, {}, TextureOperation::NONE, true ) );
        SCOPE_EXIT { material.setTexture( slot, INVALID_HANDLE<Texture>, {}, TextureOperation::NONE ); };
        const Handle<Texture> bound = material.getTexture( slot );
        REQUIRE( ResourceCache::Inspect( bound )._state == ResourceState::RES_LOADED );
        CHECK( Get( bound )->layerCount() == 4u );
        CHECK( Get( bound )->descriptor()._baseFormat == (incompatible ? GFXImageFormat::RGBA : GFXImageFormat::RED) );

        if ( incompatible )
        {
            // Updates need the real dimensions. A failed load must neither reuse the placeholder nor clear the slot.
            descriptor._propertyDescriptor._allowRegionUpdates = true;
            CHECK_FALSE( material.setTexture( slot, descriptor, {}, TextureOperation::REPLACE ) );
            CHECK( material.getTexture( slot ) == bound );
        }

        // A texture that only the scene file names keeps the operation saved beside it
        XML::Document tree;
        const XML::Node xmlMaterial = tree.root().appendChild( "Material" );
        xmlMaterial.appendChild( "version" ).setValue( size_t{ 1u } );
        const XML::Node xmlTexture = xmlMaterial.ensureChild( "texture" ).ensureChild( "ROUGHNESS" );
        xmlTexture.ensureChild( "name" ).setText( "large.pgm" );
        xmlTexture.ensureChild( "path" ).setText( directory.string() );
        xmlTexture.ensureChild( "usage" ).setText( "REPLACE" );
        Material loaded{ ResourceDescriptor<Material>{ "xml-texture-material" } };

        // Its entries carry no texture type, so a cube set by code must not turn into a flat array
        ResourceDescriptor<Texture> cubeDescriptor{ "xml-cube" };
        cubeDescriptor.assetName( "large.pgm,large.pgm,large.pgm,large.pgm,large.pgm,large.pgm" );
        cubeDescriptor.assetLocation( directory );
        cubeDescriptor._propertyDescriptor._texType = TextureType::TEXTURE_CUBE_ARRAY;
        REQUIRE( loaded.setTexture( TextureSlot::UNIT0, cubeDescriptor, {}, TextureOperation::NONE ) );
        const Handle<Texture> cube = loaded.getTexture( TextureSlot::UNIT0 );
        const XML::Node xmlCube = xmlMaterial.ensureChild( "texture" ).ensureChild( "UNIT0" );
        xmlCube.ensureChild( "name" ).setText( "small.pgm,small.pgm,small.pgm,small.pgm,small.pgm,small.pgm" );
        xmlCube.ensureChild( "path" ).setText( directory.string() );

        loaded.loadFromXML( xmlMaterial );
        SCOPE_EXIT
        {
            loaded.setTexture( TextureSlot::ROUGHNESS, INVALID_HANDLE<Texture>, {}, TextureOperation::NONE );
            loaded.setTexture( TextureSlot::UNIT0, INVALID_HANDLE<Texture>, {}, TextureOperation::NONE );
        };
        CHECK( loaded.getTexture( TextureSlot::ROUGHNESS ) != INVALID_HANDLE<Texture> );
        CHECK( loaded.getTextureInfo( TextureSlot::ROUGHNESS )._operation == TextureOperation::REPLACE );
        CHECK( loaded.getTexture( TextureSlot::UNIT0 ) == cube );
    }

    TEST_CASE( "A retained reference keeps a cached resource loaded", "[resources][shader]" )
    {
        platformInitRunListener::PlatformInit();
        const platformInitRunListener::LocalizationScope localization{};
        const auto suffix = std::chrono::steady_clock::now().time_since_epoch().count();
        const auto directory = getTemporaryDirectory().fileSystemPath() / ("divide-retain-fixture-" + std::to_string( suffix ));
        const auto editorDirectory = directory / "Editor";
        REQUIRE( createDirectory( ResourcePath{ editorDirectory } ) == FileError::NONE );
        const ResourcePath previousXML = Paths::g_xmlDataLocation;
        Paths::g_xmlDataLocation = ResourcePath{ directory.string() };
        SCOPE_EXIT
        {
            Paths::g_xmlDataLocation = previousXML;
            const FileError removeError = removeDirectory( ResourcePath{ directory } );
            DIVIDE_UNUSED( removeError );
        };
        Application app;
        Kernel kernel{ EngineCommandLine{}, app };
        PlatformContext& context = kernel.platformContext();
        SCOPE_EXIT
        {
            Attorney::KernelTestAccess::ReleaseUninitializedManagers( kernel );
            context.terminate();
        };
        TaskPool& loader = context.taskPool( TaskPoolType::ASSET_LOADER );
        REQUIRE( loader.init( 1u ) );
        SCOPE_EXIT { loader.shutdown(); };
        InitConditionalWait( context );
        ResourceCache::Init( RenderAPI::None, context );
        SCOPE_EXIT { ResourceCache::Stop(); };

        ResourceDescriptor<Texture> descriptor{ "retained-reference-texture" };
        descriptor.waitForReady( true );
        Handle<Texture> texture = CreateResource( descriptor );
        REQUIRE( texture != INVALID_HANDLE<Texture> );
        const Handle<Texture> original = texture;

        const Texture* resource = Get( texture );
        REQUIRE( resource != nullptr );
        Handle<Texture> retained = ResourceCache::RetainResource( resource );
        CHECK( retained == original );

        DestroyResource( texture );
        ResourceCache::OnFrameStart();
        CHECK( ResourceCache::Inspect( original )._state == ResourceState::RES_LOADED );

        DestroyResource( retained );
        ResourceCache::OnFrameStart();
        CHECK( ResourceCache::Inspect( original )._state == ResourceState::RES_UNKNOWN );
    }

    TEST_CASE( "Fresh imported material instances accept scene overrides without changing the template", "[mesh_import][materials][render_smoke]" )
    {
        platformInitRunListener::PlatformInit();
        const platformInitRunListener::LocalizationScope localization{};
        const auto suffix = std::chrono::steady_clock::now().time_since_epoch().count();
        const auto directory = getTemporaryDirectory().fileSystemPath() / ("divide-material-fixture-" + std::to_string( suffix ));
        const auto editorDirectory = directory / "Editor";
        REQUIRE( createDirectory( ResourcePath{ editorDirectory } ) == FileError::NONE );
        const ResourcePath previousXML = Paths::g_xmlDataLocation;
        Paths::g_xmlDataLocation = ResourcePath{ directory.string() };
        SCOPE_EXIT
        {
            Paths::g_xmlDataLocation = previousXML;
            const FileError removeError = removeDirectory( ResourcePath{ directory } );
            DIVIDE_UNUSED( removeError );
        };
        Application app;
        Kernel kernel{ EngineCommandLine{}, app };
        PlatformContext& context = kernel.platformContext();
        SCOPE_EXIT
        {
            Attorney::KernelTestAccess::ReleaseUninitializedManagers( kernel );
            context.terminate();
        };
        Attorney::GFXDeviceTestAccess::InitializeShaderQueue( context.gfx() );
        TaskPool& loader = context.taskPool( TaskPoolType::ASSET_LOADER );
        REQUIRE( loader.init( 1u ) );
        SCOPE_EXIT { loader.shutdown(); };
        InitConditionalWait( context );
        ResourceCache::Init( RenderAPI::None, context );
        SCOPE_EXIT { ResourceCache::Stop(); };

        Handle<Material> source = CreateResource( ResourceDescriptor<Material>{ "fresh-import-template-test" } );
        Handle<Material> instance = INVALID_HANDLE<Material>;
        Handle<Material> otherInstance = INVALID_HANDLE<Material>;
        SCOPE_EXIT
        {
            DestroyResource( otherInstance );
            DestroyResource( instance );
            DestroyResource( source );
        };
        REQUIRE( source != INVALID_HANDLE<Material> );
        Material* sourceMaterial = Get( source );
        sourceMaterial->ignoreXMLData( true );
        sourceMaterial->properties().specular( {1.f, 1.f, 1.f} );
        sourceMaterial->properties().doubleSided( false );
        CHECK_FALSE( sourceMaterial->hasOwnShaders() );
        CHECK( sourceMaterial->usesStandardShaders() );
        const bool hasOwnShaders = GENERATE( false, true );
        if ( hasOwnShaders )
        {
            sourceMaterial->computeShaderCBK( []( Material*, const RenderStagePass& ) { return ShaderProgramDescriptor{}; } );
        }
        else
        {
            Material::ShaderData shaders = sourceMaterial->baseShaderData();
            shaders._colourShaderVertSource = "tree";
            sourceMaterial->baseShaderData( shaders );
        }
        const bool allowXMLOverrides = GENERATE( false, true );
        REQUIRE( Material::Clone( source, instance, "_scene-instance", allowXMLOverrides ) );
        REQUIRE( Material::Clone( source, otherInstance, "_other-instance", allowXMLOverrides ) );
        Material* instanceMaterial = Get( instance );
        REQUIRE( instanceMaterial->ignoreXMLData() == !allowXMLOverrides );
        CHECK( instanceMaterial->hasOwnShaders() == hasOwnShaders );
        CHECK_FALSE( instanceMaterial->usesStandardShaders() );
        CHECK( MaterialAppearance{ *instanceMaterial }.fits( *Get( otherInstance ) ) ); // Objects that started with the same material share its shaders
        CHECK_FALSE( MaterialAppearance{ *instanceMaterial }.fits( Material{ ResourceDescriptor<Material>{ "other-material" } } ) );

        XML::Document overrides;
        const XML::Node overrideMaterial = overrides.root().appendChild( "Material" );
        overrideMaterial.appendChild( "version" ).setValue( 1u );
        const XML::Node specular = overrideMaterial.appendChild( "specular" );
        specular.setAttribute( "r", 0.f );
        specular.setAttribute( "g", 0.f );
        specular.setAttribute( "b", 0.f );
        overrideMaterial.appendChild( "doubleSided" ).setValue( true );
        instanceMaterial->loadFromXML( overrideMaterial );
        CHECK( instanceMaterial->properties().specular() == float3{allowXMLOverrides ? 0.f : 1.f} );
        CHECK( instanceMaterial->properties().doubleSided() == allowXMLOverrides );
        CHECK( sourceMaterial->ignoreXMLData() );
        CHECK( sourceMaterial->properties().specular() == float3{1.f} );
        CHECK_FALSE( sourceMaterial->properties().doubleSided() );
    }

    TEST_CASE( "A cloned material without textures builds its own extension block", "[materials][transmission]" )
    {
        platformInitRunListener::PlatformInit();
        const platformInitRunListener::LocalizationScope localization{};
        const auto suffix = std::chrono::steady_clock::now().time_since_epoch().count();
        const auto directory = getTemporaryDirectory().fileSystemPath() / ("divide-material-fixture-" + std::to_string( suffix ));
        const auto editorDirectory = directory / "Editor";
        REQUIRE( createDirectory( ResourcePath{ editorDirectory } ) == FileError::NONE );
        const ResourcePath previousXML = Paths::g_xmlDataLocation;
        Paths::g_xmlDataLocation = ResourcePath{ directory.string() };
        SCOPE_EXIT
        {
            Paths::g_xmlDataLocation = previousXML;
            const FileError removeError = removeDirectory( ResourcePath{ directory } );
            DIVIDE_UNUSED( removeError );
        };
        Application app;
        Kernel kernel{ EngineCommandLine{}, app };
        PlatformContext& context = kernel.platformContext();
        SCOPE_EXIT
        {
            Attorney::KernelTestAccess::ReleaseUninitializedManagers( kernel );
            context.terminate();
        };
        Attorney::GFXDeviceTestAccess::InitializeShaderQueue( context.gfx() );
        TaskPool& loader = context.taskPool( TaskPoolType::ASSET_LOADER );
        REQUIRE( loader.init( 1u ) );
        SCOPE_EXIT { loader.shutdown(); };
        InitConditionalWait( context );
        ResourceCache::Init( RenderAPI::None, context );
        SCOPE_EXIT { ResourceCache::Stop(); };

        Handle<Material> source = CreateResource( ResourceDescriptor<Material>{ "clone-extension-template-test" } );
        Handle<Material> instance = INVALID_HANDLE<Material>;
        SCOPE_EXIT
        {
            DestroyResource( instance );
            DestroyResource( source );
        };
        REQUIRE( source != INVALID_HANDLE<Material> );
        Material* sourceMaterial = Get( source );
        sourceMaterial->properties().transmission( 0.5f );
        auto ret = sourceMaterial->update( 0u );
        DIVIDE_UNUSED( ret );
        REQUIRE( MaterialTestAccess::ExtensionOffset( *sourceMaterial ) != 0u );

        REQUIRE( Material::Clone( source, instance, "_transmissive-instance", false ) );
        Material* instanceMaterial = Get( instance );
        ret = instanceMaterial->update( 0u );
        // The pool shares identical blocks, so the clone holds its own reference to the source's block
        CHECK( MaterialTestAccess::ExtensionOffset( *instanceMaterial ) == MaterialTestAccess::ExtensionOffset( *sourceMaterial ) );
    }

    TEST_CASE( "A texture slot's label names its texture until the slot is rebound", "[materials][texture]" )
    {
        platformInitRunListener::PlatformInit();
        const platformInitRunListener::LocalizationScope localization{};
        const auto suffix = std::chrono::steady_clock::now().time_since_epoch().count();
        const ResourcePath directory{ getTemporaryDirectory().fileSystemPath() / ("divide-slot-label-" + std::to_string( suffix )) };
        REQUIRE( createDirectory( directory / "Editor" ) == FileError::NONE );
        const ResourcePath previousXML = Paths::g_xmlDataLocation;
        Paths::g_xmlDataLocation = directory;
        SCOPE_EXIT
        {
            Paths::g_xmlDataLocation = previousXML;
            const FileError removeError = removeDirectory( directory );
            DIVIDE_UNUSED( removeError );
        };
        Application app;
        Kernel kernel{ EngineCommandLine{}, app };
        PlatformContext& context = kernel.platformContext();
        SCOPE_EXIT
        {
            Attorney::KernelTestAccess::ReleaseUninitializedManagers( kernel );
            context.terminate();
        };
        Attorney::GFXDeviceTestAccess::InitializeShaderQueue( context.gfx() );
        TaskPool& loader = context.taskPool( TaskPoolType::ASSET_LOADER );
        REQUIRE( loader.init( 1u ) );
        SCOPE_EXIT { loader.shutdown(); };
        InitConditionalWait( context );
        ResourceCache::Init( RenderAPI::None, context );
        SCOPE_EXIT { ResourceCache::Stop(); };

        constexpr std::string_view mask = "P5\n1 1\n255\nA";
        REQUIRE( writeFile( directory, "mask.pgm", mask.data(), mask.size(), FileType::BINARY ) == FileError::NONE );
        ResourceDescriptor<Texture> descriptor{ "slot-label-mask" };
        descriptor.assetLocation( directory );
        descriptor.assetName( "mask.pgm" );
        descriptor._propertyDescriptor._textureOptions._alphaChannelTransparency = false;

        Handle<Material> source = CreateResource( ResourceDescriptor<Material>{ "slot-label-template-test" } );
        Handle<Material> instance = INVALID_HANDLE<Material>;
        SCOPE_EXIT
        {
            DestroyResource( instance );
            DestroyResource( source );
        };
        REQUIRE( source != INVALID_HANDLE<Material> );
        Material* sourceMaterial = Get( source );

        constexpr TextureSlot slot = TextureSlot::OCCLUSION;
        REQUIRE( sourceMaterial->setTexture( slot, descriptor, {}, TextureOperation::NONE ) );
        CHECK( sourceMaterial->getTextureInfo( slot )._label == nullptr );

        constexpr const char* label = "Test mask";
        sourceMaterial->setTextureLabel( slot, label );
        CHECK( sourceMaterial->getTextureInfo( slot )._label == label );

        // An instance binds the same texture, so the label still describes it
        REQUIRE( Material::Clone( source, instance, "_labelled-instance", false ) );
        CHECK( Get( instance )->getTextureInfo( slot )._label == label );

        REQUIRE( sourceMaterial->setTexture( slot, INVALID_HANDLE<Texture>, {}, TextureOperation::NONE ) );
        CHECK( sourceMaterial->getTextureInfo( slot )._label == nullptr );
        CHECK( Get( instance )->getTextureInfo( slot )._label == label );
    }

    TEST_CASE( "A material cloned before its source applies a global shader rebuild still applies it", "[materials][startup]" )
    {
        platformInitRunListener::PlatformInit();
        const platformInitRunListener::LocalizationScope localization{};
        const auto suffix = std::chrono::steady_clock::now().time_since_epoch().count();
        const auto directory = getTemporaryDirectory().fileSystemPath() / ("divide-material-fixture-" + std::to_string( suffix ));
        const auto editorDirectory = directory / "Editor";
        REQUIRE( createDirectory( ResourcePath{ editorDirectory } ) == FileError::NONE );
        const ResourcePath previousXML = Paths::g_xmlDataLocation;
        Paths::g_xmlDataLocation = ResourcePath{ directory.string() };
        SCOPE_EXIT
        {
            Paths::g_xmlDataLocation = previousXML;
            const FileError removeError = removeDirectory( ResourcePath{ directory } );
            DIVIDE_UNUSED( removeError );
        };
        Application app;
        Kernel kernel{ EngineCommandLine{}, app };
        PlatformContext& context = kernel.platformContext();
        SCOPE_EXIT
        {
            Attorney::KernelTestAccess::ReleaseUninitializedManagers( kernel );
            context.terminate();
        };
        Attorney::GFXDeviceTestAccess::InitializeShaderQueue( context.gfx() );
        TaskPool& loader = context.taskPool( TaskPoolType::ASSET_LOADER );
        REQUIRE( loader.init( 1u ) );
        SCOPE_EXIT { loader.shutdown(); };
        InitConditionalWait( context );
        ResourceCache::Init( RenderAPI::None, context );
        SCOPE_EXIT { ResourceCache::Stop(); };

        Handle<Material> source = CreateResource( ResourceDescriptor<Material>{ "clone-epoch-template-test" } );
        Handle<Material> instance = INVALID_HANDLE<Material>;
        SCOPE_EXIT
        {
            DestroyResource( instance );
            DestroyResource( source );
        };
        REQUIRE( source != INVALID_HANDLE<Material> );
        Material* sourceMaterial = Get( source );
        auto ret = sourceMaterial->update( 0u );
        DIVIDE_UNUSED( ret );
        REQUIRE_FALSE( MaterialTestAccess::ShadersOutdated( *sourceMaterial ) );

        Material::RecomputeShaders();
        REQUIRE( Material::Clone( source, instance, "_outdated-instance", false ) );
        Material* instanceMaterial = Get( instance );
        CHECK( MaterialTestAccess::ShadersOutdated( *instanceMaterial ) );
        CHECK( ( instanceMaterial->update( 0u ) & to_base( MaterialUpdateResult::NEW_SHADER ) ) != 0u );
        CHECK_FALSE( MaterialTestAccess::ShadersOutdated( *instanceMaterial ) );
        // Updating the clone does not apply the rebuild to its source
        CHECK( MaterialTestAccess::ShadersOutdated( *sourceMaterial ) );
    }

    TEST_CASE( "Material alpha selection honours active texture operations", "[materials][transparency][render_smoke]" )
    {
        MaterialTestAccess::TransparencyInputs inputs{};
        inputs._baseAlpha = 0.5f;
        inputs._albedoOperation = TextureOperation::REPLACE;
        CHECK( MaterialTestAccess::SelectTransparency( inputs ) == TranslucencySource::ALBEDO_COLOUR );

        inputs._hasAlbedo = true;
        CHECK( MaterialTestAccess::SelectTransparency( inputs ) == TranslucencySource::COUNT );
        inputs._albedoHasTransparency = true;
        CHECK( MaterialTestAccess::SelectTransparency( inputs ) == TranslucencySource::ALBEDO_TEX );
        inputs._albedoOperation = TextureOperation::MULTIPLY;
        inputs._hasOpacity = true;
        inputs._opacityOperation = TextureOperation::MULTIPLY;
        CHECK( MaterialTestAccess::SelectTransparency( inputs ) == TranslucencySource::OPACITY_MAP_R );
        inputs._opacityUsesAlpha = true;
        CHECK( MaterialTestAccess::SelectTransparency( inputs ) == TranslucencySource::OPACITY_MAP_A );
        inputs._opacityOperation = TextureOperation::NONE;
        CHECK( MaterialTestAccess::SelectTransparency( inputs ) == TranslucencySource::ALBEDO_TEX );
        inputs._ignoreAlbedoAlpha = true;
        CHECK( MaterialTestAccess::SelectTransparency( inputs ) == TranslucencySource::ALBEDO_COLOUR );
        // An opacity map that repeats the albedo image is read from the albedo alpha; ignoring diffuse alpha keeps it.
        inputs._albedoAlphaIsOpacity = true;
        CHECK( MaterialTestAccess::SelectTransparency( inputs ) == TranslucencySource::ALBEDO_TEX );
        inputs._albedoAlphaIsOpacity = false;
        inputs._albedoOperation = TextureOperation::NONE;
        CHECK( MaterialTestAccess::SelectTransparency( inputs ) == TranslucencySource::ALBEDO_COLOUR );
        inputs._enabled = false;
        CHECK( MaterialTestAccess::SelectTransparency( inputs ) == TranslucencySource::COUNT );
    }

    TEST_CASE( "Transmission blends through the colour path unless a texture supplies alpha", "[materials][transparency][transmission]" )
    {
        MaterialTestAccess::TransparencyInputs inputs{};
        CHECK( MaterialTestAccess::SelectTransparency( inputs ) == TranslucencySource::COUNT );

        inputs._hasTransmission = true;
        CHECK( MaterialTestAccess::SelectTransparency( inputs ) == TranslucencySource::ALBEDO_COLOUR );

        // A texture that holds alpha stays the source
        inputs._hasAlbedo = true;
        inputs._albedoOperation = TextureOperation::MULTIPLY;
        inputs._albedoHasTransparency = true;
        CHECK( MaterialTestAccess::SelectTransparency( inputs ) == TranslucencySource::ALBEDO_TEX );

        // With transparency off the texture alpha is ignored, but transmission still blends
        inputs._enabled = false;
        CHECK( MaterialTestAccess::SelectTransparency( inputs ) == TranslucencySource::ALBEDO_COLOUR );

        inputs._hasTransmission = false;
        CHECK( MaterialTestAccess::SelectTransparency( inputs ) == TranslucencySource::COUNT );
    }

    TEST_CASE( "Vertex alpha needs the colour path unless a texture or opacity map supplies alpha", "[materials][transparency][alpha_test]" )
    {
        MaterialTestAccess::TransparencyInputs inputs{};
        CHECK( MaterialTestAccess::SelectTransparency( inputs ) == TranslucencySource::COUNT );

        inputs._vertexAlpha = true;
        CHECK( MaterialTestAccess::SelectTransparency( inputs ) == TranslucencySource::ALBEDO_COLOUR );

        inputs._hasAlbedo = true;
        inputs._albedoOperation = TextureOperation::MULTIPLY;
        CHECK( MaterialTestAccess::SelectTransparency( inputs ) == TranslucencySource::ALBEDO_COLOUR );

        inputs._albedoHasTransparency = true;
        CHECK( MaterialTestAccess::SelectTransparency( inputs ) == TranslucencySource::ALBEDO_TEX );

        inputs._enabled = false;
        CHECK( MaterialTestAccess::SelectTransparency( inputs ) == TranslucencySource::COUNT );
    }

    TEST_CASE( "Explicit cutout and blend modes honour vertex alpha; opaque and content-driven modes ignore it", "[materials][transparency][alpha_test]" )
    {
        Material material{ ResourceDescriptor<Material>{ "vertex-alpha-mode-test" } };
        material.properties().multipliesByVertexColour( true );

        AttributeMap attributes{};
        AttributeDescriptor& colour = attributes._attributes[to_base( AttribLocation::COLOR )];
        colour._componentsPerElement = 4u;
        colour._dataType = GFXDataFormat::UNSIGNED_SHORT;
        colour._normalized = true;
        material.setPipelineLayout( PrimitiveTopology::TRIANGLES, attributes );

        const auto refresh = [&material]()
        {
            auto ret = material.update( 0u );
            DIVIDE_UNUSED( ret );
        };

        SECTION( "Opaque" )
        {
            material.properties().toggleTransparency( false );
            refresh();
            CHECK_FALSE( material.hasTransparency() );
        }
        SECTION( "Blend" )
        {
            material.properties().alphaTested( false );
            refresh();
            REQUIRE( material.hasTransparency() );
            CHECK_FALSE( material.isAlphaTested() );
        }
        SECTION( "Cutout" )
        {
            material.properties().alphaTested( true );
            refresh();
            REQUIRE( material.hasTransparency() );
            CHECK( material.isAlphaTested() );
        }
        SECTION( "Content-driven" )
        {
            material.properties().alphaModeFromContent( true );
            refresh();
            CHECK_FALSE( material.hasTransparency() );
        }
        SECTION( "Vertex colours switched on after the first update" )
        {
            material.properties().multipliesByVertexColour( false );
            material.properties().alphaTested( false );
            refresh();
            REQUIRE_FALSE( material.hasTransparency() );

            material.properties().multipliesByVertexColour( true );
            refresh();
            CHECK( material.hasTransparency() );
        }
        SECTION( "Without a colour stream" )
        {
            material.properties().alphaTested( false );
            material.setPipelineLayout( PrimitiveTopology::TRIANGLES, AttributeMap{} );
            refresh();
            CHECK_FALSE( material.hasTransparency() );
        }
    }

    TEST_CASE( "An explicit cutout reaches the alpha test for any base alpha below one", "[materials][transparency][alpha_test]" )
    {
        Material material{ ResourceDescriptor<Material>{ "explicit-cutout-base-alpha-test" } };
        material.setPipelineLayout( PrimitiveTopology::TRIANGLES, AttributeMap{} );
        material.properties().baseColour( FColour4( 1.f, 1.f, 1.f, 0.97f ) );
        material.properties().alphaCutoff( 0.99f );

        const auto refresh = [&material]()
        {
            auto ret = material.update( 0u );
            DIVIDE_UNUSED( ret );
        };

        SECTION( "Blend and content-driven modes keep near-opaque base colours opaque" )
        {
            material.properties().alphaTested( false );
            refresh();
            CHECK_FALSE( material.hasTransparency() );

            material.properties().alphaModeFromContent( true );
            refresh();
            CHECK_FALSE( material.hasTransparency() );
        }
        SECTION( "A cutout switched on after the first update" )
        {
            material.properties().alphaTested( false );
            refresh();
            REQUIRE_FALSE( material.hasTransparency() );

            material.properties().alphaTested( true );
            refresh();
            CHECK( material.properties().translucencySource() == TranslucencySource::ALBEDO_COLOUR );
            CHECK( material.isAlphaTested() );
        }
        SECTION( "An opaque base colour gains no alpha test" )
        {
            material.properties().baseColour( FColour4( 1.f, 1.f, 1.f, 1.f ) );
            material.properties().alphaTested( true );
            refresh();
            CHECK_FALSE( material.hasTransparency() );
        }
    }

    TEST_CASE( "Alpha-tested materials need transparency and write their own depth once", "[materials][transparency][alpha_test]" )
    {
        Material material{ ResourceDescriptor<Material>{ "alpha-tested-state-test" } };
        auto ret = material.update( 0u );
        DIVIDE_UNUSED( ret );

        material.properties().alphaTested( true );
        CHECK( ( material.update( 0u ) & to_base( MaterialUpdateResult::NEW_SHADER ) ) != 0u );
        CHECK_FALSE( material.hasTransparency() );
        CHECK_FALSE( material.isAlphaTested() );

        material.properties().baseColour( FColour4( 1.f, 1.f, 1.f, 0.5f ) );
        ret = material.update( 0u );
        DIVIDE_UNUSED( ret );
        REQUIRE( material.hasTransparency() );
        CHECK( material.isAlphaTested() );

        const RenderStagePass colourPass{ RenderStage::DISPLAY, RenderPassType::MAIN_PASS };
        const RenderStagePass shadowPass{ RenderStage::SHADOW, RenderPassType::MAIN_PASS, 0u, static_cast<RenderStagePass::VariantType>( ShadowType::CSM ) };

        material.clearRenderStates();
        for ( const RenderStage stage : { RenderStage::DISPLAY, RenderStage::REFLECTION, RenderStage::REFRACTION, RenderStage::NODE_PREVIEW } )
        {
            CAPTURE( stage );
            // A stage with an alpha-tested depth pass shades exactly what that pass left visible
            const bool depthFirst = material.hasAlphaTestedDepthPass( stage );
            CHECK( depthFirst == HasAlphaTestedDepthPass( stage ) );
            const RenderStateBlock colour = material.getOrCreateRenderStateBlock( { stage, RenderPassType::MAIN_PASS } );
            CHECK( colour._depthWriteEnabled == !depthFirst );
            CHECK( colour._zFunc == ( depthFirst ? ComparisonFunction::EQUAL : ComparisonFunction::LEQUAL ) );
            CHECK( colour._cullMode == CullMode::NONE );
            if ( depthFirst )
            {
                const RenderStateBlock depth = material.getOrCreateRenderStateBlock( { stage, RenderPassType::PRE_PASS } );
                CHECK( depth._depthWriteEnabled );
                CHECK( depth._zFunc == ComparisonFunction::LEQUAL );
                CHECK( depth._cullMode == colour._cullMode );
            }
        }
        {
            const RenderStateBlock& shadow = material.getOrCreateRenderStateBlock( shadowPass );
            CHECK( shadow._depthWriteEnabled );
            CHECK( shadow._cullMode == CullMode::BACK );
        }

        material.properties().alphaTested( false );
        CHECK( ( material.update( 0u ) & to_base( MaterialUpdateResult::NEW_SHADER ) ) != 0u );
        CHECK_FALSE( material.isAlphaTested() );

        material.clearRenderStates();
        const RenderStateBlock& blended = material.getOrCreateRenderStateBlock( colourPass );
        CHECK_FALSE( blended._depthWriteEnabled );
        CHECK( blended._zFunc == ComparisonFunction::EQUAL );
    }

    TEST_CASE( "Saved and edited render states keep depth-first cutouts paired", "[materials][alpha_test]" )
    {
        const RenderStagePass depthPass{ RenderStage::DISPLAY, RenderPassType::PRE_PASS };
        const RenderStagePass colourPass{ RenderStage::DISPLAY, RenderPassType::MAIN_PASS };
        REQUIRE( HasAlphaTestedDepthPass( colourPass._stage ) );

        const auto makeCutout = []( Material& material )
        {
            material.properties().alphaTested( true );
            material.properties().baseColour( FColour4( 1.f, 1.f, 1.f, 0.5f ) );
            auto ret = material.update( 0u );
            DIVIDE_UNUSED( ret );
            REQUIRE( material.hasAlphaTestedDepthPass( RenderStage::DISPLAY ) );
        };

        const auto checkPaired = [depthPass, colourPass]( Material& material )
        {
            const RenderStateBlock colour = material.getOrCreateRenderStateBlock( colourPass );
            CHECK( colour._zFunc == ComparisonFunction::EQUAL );
            CHECK( colour._depthTestEnabled );
            CHECK_FALSE( colour._depthWriteEnabled );

            RenderStateBlock expectedDepth = colour;
            expectedDepth._zFunc = ComparisonFunction::LEQUAL;
            expectedDepth._depthWriteEnabled = true;
            expectedDepth._stencilWriteMask = 0u;
            CHECK( material.getOrCreateRenderStateBlock( depthPass ) == expectedDepth );
        };

        constexpr std::array<void ( * )( RenderStateBlock& ), 7> edits =
        {
            []( RenderStateBlock& state ) { state._zFunc = ComparisonFunction::ALWAYS; },
            []( RenderStateBlock& state ) { state._depthWriteEnabled = !state._depthWriteEnabled; },
            []( RenderStateBlock& state ) { state._depthTestEnabled = false; },
            []( RenderStateBlock& state ) { state._zBias = 1.f; state._zUnits = 2.f; },
            []( RenderStateBlock& state ) { state._cullMode = CullMode::FRONT; },
            []( RenderStateBlock& state ) { state._fillMode = FillMode::WIREFRAME; },
            // A stencil write by the depth pass would make the colour pass fail this test
            []( RenderStateBlock& state )
            {
                state._stencilEnabled   = true;
                state._stencilFunc      = ComparisonFunction::NEQUAL;
                state._stencilPassOp    = StencilOperation::REPLACE;
                state._stencilRef       = 1u;
                state._stencilMask      = 1u;
                state._stencilWriteMask = 1u;
            }
        };

        for ( const RenderStagePass& editedPass : { depthPass, colourPass } )
        {
            for ( size_t i = 0u; i < edits.size(); ++i )
            {
                CAPTURE( editedPass._passType, i );

                Material edited{ ResourceDescriptor<Material>{ "alpha-tested-edit-test" } };
                makeCutout( edited );
                checkPaired( edited );

                RenderStateBlock state = edited.getOrCreateRenderStateBlock( editedPass );
                edits[i]( state );
                edited.setRenderStateBlock( state, editedPass._stage, editedPass._passType );
                checkPaired( edited );

                // Saved while it still had a single pass
                Material singlePass{ ResourceDescriptor<Material>{ "alpha-tested-single-pass-test" } };
                state = singlePass.getOrCreateRenderStateBlock( editedPass );
                edits[i]( state );
                singlePass.setRenderStateBlock( state, editedPass._stage, editedPass._passType );

                XML::Document tree;
                const XML::Node savedMaterial = tree.root().appendChild( "Material" );
                singlePass.saveToXML( savedMaterial );

                Material loaded{ ResourceDescriptor<Material>{ "alpha-tested-load-test" } };
                loaded.loadFromXML( savedMaterial );
                CHECK( loaded.getOrCreateRenderStateBlock( editedPass ) == state );
                makeCutout( loaded );
                checkPaired( loaded );

                // The edit is kept as it was made and applies again once the material draws in a single pass
                CHECK( loaded.editedRenderStateFields( editedPass ) == singlePass.editedRenderStateFields( editedPass ) );
                loaded.properties().alphaTested( false );
                auto ret = loaded.update( 0u );
                DIVIDE_UNUSED( ret );
                loaded.clearRenderStates();
                CHECK( loaded.getOrCreateRenderStateBlock( editedPass ) == state );
            }
        }

        // The depth pass follows edits that both passes can share
        Material biased{ ResourceDescriptor<Material>{ "alpha-tested-bias-test" } };
        makeCutout( biased );
        RenderStateBlock colour = biased.getOrCreateRenderStateBlock( colourPass );
        colour._zBias = 1.f;
        biased.setRenderStateBlock( colour, colourPass._stage, colourPass._passType );
        CHECK( COMPARE( biased.getOrCreateRenderStateBlock( depthPass )._zBias, 1.f ) );

        // A second edit keeps the first one, which pairing hides
        Material editedTwice{ ResourceDescriptor<Material>{ "alpha-tested-second-edit-test" } };
        makeCutout( editedTwice );
        RenderStateBlock depth = editedTwice.getOrCreateRenderStateBlock( depthPass );
        depth._zBias = 1.f;
        editedTwice.setRenderStateBlock( depth, depthPass._stage, depthPass._passType );
        depth = editedTwice.getOrCreateRenderStateBlock( depthPass );
        REQUIRE( COMPARE( depth._zBias, 0.f ) );
        depth._fillMode = FillMode::WIREFRAME;
        editedTwice.setRenderStateBlock( depth, depthPass._stage, depthPass._passType );
        checkPaired( editedTwice );

        XML::Document tree;
        const XML::Node savedMaterial = tree.root().appendChild( "Material" );
        editedTwice.saveToXML( savedMaterial );
        Material loaded{ ResourceDescriptor<Material>{ "alpha-tested-second-edit-load-test" } };
        loaded.loadFromXML( savedMaterial );
        loaded.properties().alphaTested( false );
        auto ret = loaded.update( 0u );
        DIVIDE_UNUSED( ret );
        loaded.clearRenderStates();
        depth = loaded.getOrCreateRenderStateBlock( depthPass );
        CHECK( COMPARE( depth._zBias, 1.f ) );
        CHECK( depth._fillMode == FillMode::WIREFRAME );
    }

    TEST_CASE( "Alpha-tested material state survives XML round trips", "[materials][alpha_test]" )
    {
        Material material{ ResourceDescriptor<Material>{ "alpha-tested-xml-test" } };
        material.properties().alphaTested( true );

        XML::Document tree;
        const XML::Node savedMaterial = tree.root().appendChild( "Material" );
        material.saveToXML( savedMaterial );
        CHECK( savedMaterial.child( "alphaTested" ).value( false ) );

        Material loaded{ ResourceDescriptor<Material>{ "alpha-tested-xml-load-test" } };
        loaded.loadFromXML( savedMaterial );
        CHECK( loaded.properties().overrides().alphaTested() );

        XML::Document legacy;
        const XML::Node legacyMaterial = legacy.root().appendChild( "Material" );
        legacyMaterial.appendChild( "version" ).setValue( savedMaterial.child( "version" ).value<size_t>( 0u ) );
        loaded.loadFromXML( legacyMaterial );
        CHECK( loaded.properties().overrides().alphaTested() );
    }

    TEST_CASE( "Saved materials keep or end the content-driven alpha mode as saved", "[materials][alpha_test]" )
    {
        Material material{ ResourceDescriptor<Material>{ "alpha-mode-xml-test" } };
        material.properties().alphaModeFromContent( true );

        XML::Document saved;
        const XML::Node savedMaterial = saved.root().appendChild( "Material" );
        material.saveToXML( savedMaterial );
        CHECK( savedMaterial.child( "alphaModeFromContent" ).value( false ) );

        Material loaded{ ResourceDescriptor<Material>{ "alpha-mode-xml-load-test" } };
        loaded.loadFromXML( savedMaterial );
        CHECK( loaded.properties().overrides().alphaModeFromContent() );

        // Saved before the key existed: alphaTested is present, alphaModeFromContent is not
        REQUIRE( savedMaterial.removeChild( savedMaterial.child( "alphaModeFromContent" ) ) );
        Material imported{ ResourceDescriptor<Material>{ "alpha-mode-xml-legacy-test" } };
        imported.properties().alphaModeFromContent( true );
        imported.loadFromXML( savedMaterial );
        CHECK( imported.properties().overrides().alphaModeFromContent() );

        // An explicit choice saved as such stays explicit
        material.properties().alphaTested( true );
        XML::Document explicitSaved;
        const XML::Node explicitMaterial = explicitSaved.root().appendChild( "Material" );
        material.saveToXML( explicitMaterial );
        Material reloaded{ ResourceDescriptor<Material>{ "alpha-mode-xml-explicit-test" } };
        reloaded.properties().alphaModeFromContent( true );
        reloaded.loadFromXML( explicitMaterial );
        CHECK_FALSE( reloaded.properties().overrides().alphaModeFromContent() );
        CHECK( reloaded.properties().overrides().alphaTested() );
    }

    TEST_CASE( "Specular anti-aliasing rebuilds the shader when toggled and survives XML round trips", "[materials][shader]" )
    {
        Material material{ ResourceDescriptor<Material>{ "specular-aa-test" } };
        material.properties().specularAntiAliasing( false );
        auto ret = material.update( 0u );
        DIVIDE_UNUSED( ret );
        const auto needsNewShader = [&material]()
        {
            return ( material.update( 0u ) & to_base( MaterialUpdateResult::NEW_SHADER ) ) != 0u;
        };

        material.properties().specularAntiAliasing( true );
        CHECK( needsNewShader() );
        material.properties().specularAntiAliasing( true );
        CHECK_FALSE( needsNewShader() );

        XML::Document tree;
        const XML::Node savedMaterial = tree.root().appendChild( "Material" );
        material.saveToXML( savedMaterial );
        CHECK( savedMaterial.child( "specularAntiAliasing" ).value( false ) );

        Material loaded{ ResourceDescriptor<Material>{ "specular-aa-load-test" } };
        loaded.loadFromXML( savedMaterial );
        CHECK( loaded.properties().specularAntiAliasing() );

        // A file saved before the setting existed keeps whatever the material already had.
        XML::Document legacy;
        const XML::Node legacyMaterial = legacy.root().appendChild( "Material" );
        legacyMaterial.appendChild( "version" ).setValue( savedMaterial.child( "version" ).value<size_t>( 0u ) );
        loaded.loadFromXML( legacyMaterial );
        CHECK( loaded.properties().specularAntiAliasing() );

        material.properties().specularAntiAliasing( false );
        CHECK( needsNewShader() );
    }

    TEST_CASE( "Rough reflections rebuild the shader when toggled and survive XML round trips", "[materials][shader]" )
    {
        Material material{ ResourceDescriptor<Material>{ "rough-reflections-test" } };
        auto ret = material.update( 0u );
        DIVIDE_UNUSED( ret );
        const auto needsNewShader = [&material]()
        {
            return ( material.update( 0u ) & to_base( MaterialUpdateResult::NEW_SHADER ) ) != 0u;
        };

        material.properties().roughReflections( true );
        CHECK( needsNewShader() );
        material.properties().roughReflections( true );
        CHECK_FALSE( needsNewShader() );

        XML::Document tree;
        const XML::Node savedMaterial = tree.root().appendChild( "Material" );
        material.saveToXML( savedMaterial );

        Material loaded{ ResourceDescriptor<Material>{ "rough-reflections-load-test" } };
        loaded.loadFromXML( savedMaterial );
        CHECK( loaded.properties().roughReflections() );
    }

    TEST_CASE( "Rough planar reflections make a dielectric reflective", "[materials]" )
    {
        Material material{ ResourceDescriptor<Material>{ "rough-dielectric-test" } };
        material.properties().metallic( 0.f );
        material.properties().roughness( 1.f );
        material.properties().reflectorType( ReflectorType::PLANAR );
        CHECK_FALSE( material.isReflective() );

        material.properties().roughReflections( true );
        CHECK( material.isReflective() );

        // The setting belongs to planar reflectors
        material.properties().reflectorType( ReflectorType::CUBE );
        CHECK_FALSE( material.isReflective() );
    }

    TEST_CASE( "Dielectric specular terms build an extension block, rebuild the shader only when they leave the defaults and survive XML round trips", "[materials][shader]" )
    {
        using MaterialExtensions::DielectricSpecular;

        const size_t blocksBefore = Material::ExtensionPool().blockCount();
        {
            Material material{ ResourceDescriptor<Material>{ "dielectric-specular-test" } };
            auto ret = material.update( 0u );
            DIVIDE_UNUSED( ret );
            const auto needsNewShader = [&material]()
            {
                return ( material.update( 0u ) & to_base( MaterialUpdateResult::NEW_SHADER ) ) != 0u;
            };

            CHECK( material.properties().dielectricSpecular().isDefault() );
            CHECK( Material::ExtensionPool().blockCount() == blocksBefore );

            const DielectricSpecular authored{ ._colour = { 2.f, 1.f, 0.5f }, ._factor = 0.f, ._ior = 1.33f };
            material.properties().dielectricSpecular( authored );
            CHECK( needsNewShader() );
            CHECK( Material::ExtensionPool().blockCount() == blocksBefore + 1u );

            // Another non-default value changes the block, not the shader
            material.properties().dielectricSpecular( DielectricSpecular{ ._factor = 0.5f } );
            CHECK_FALSE( needsNewShader() );
            CHECK( Material::ExtensionPool().blockCount() == blocksBefore + 1u );
            material.properties().dielectricSpecular( authored );
            CHECK_FALSE( needsNewShader() );

            XML::Document tree;
            const XML::Node savedMaterial = tree.root().appendChild( "Material" );
            material.saveToXML( savedMaterial );

            Material loaded{ ResourceDescriptor<Material>{ "dielectric-specular-load-test" } };
            loaded.loadFromXML( savedMaterial );
            CHECK( loaded.properties().dielectricSpecular() == authored );

            // A file saved before the values existed keeps what the material already had
            XML::Document legacy;
            const XML::Node legacyMaterial = legacy.root().appendChild( "Material" );
            legacyMaterial.appendChild( "version" ).setValue( savedMaterial.child( "version" ).value<size_t>( 0u ) );
            loaded.loadFromXML( legacyMaterial );
            CHECK( loaded.properties().dielectricSpecular() == authored );

            material.properties().dielectricSpecular( DielectricSpecular{} );
            CHECK( needsNewShader() );
            CHECK( Material::ExtensionPool().blockCount() == blocksBefore );
        }
        CHECK( Material::ExtensionPool().blockCount() == blocksBefore );
    }

    TEST_CASE( "Blinn-Phong exponents convert to the GGX roughness of the same lobe width", "[materials][pbr]" )
    {
        using namespace LegacyMaterial;

        CHECK( BlinnPhongExponentToRoughness( 0.f ) == Catch::Approx( 1.f ) );
        CHECK( BlinnPhongExponentToRoughness( -5.f ) == Catch::Approx( 1.f ) );
        CHECK( BlinnPhongExponentToRoughness( 1000.f ) == Catch::Approx( 0.2114f ).margin( 1e-4f ) );

        F32 previous = 2.f;
        for ( const F32 exponent : { 0.f, 1.f, 5.f, 20.f, 60.f, 150.f, 400.f, 1000.f, 8192.f } )
        {
            CAPTURE( exponent );
            const F32 roughness = BlinnPhongExponentToRoughness( exponent );
            CHECK( roughness < previous );
            CHECK( roughness > 0.f );
            CHECK( roughness <= 1.f );
            // GGX alpha is roughness squared; a Blinn-Phong lobe of exponent n matches alpha^2 = 2 / (n + 2).
            const F32 alpha = roughness * roughness;
            CHECK( alpha * alpha * (exponent + 2.f) == Catch::Approx( 2.f ) );
            previous = roughness;
        }

        CHECK( SavedShininessToExponent( 0.f ) == Catch::Approx( 0.f ) );
        CHECK( SavedShininessToExponent( SAVED_SHININESS_RANGE ) == Catch::Approx( AUTHORED_SHININESS_RANGE ) );
        CHECK( SavedShininessToExponent( -1.f ) == Catch::Approx( 0.f ) );

        CHECK( Roughness( FColour3{ 0.f, 0.f, 0.f }, 1000.f ) == Catch::Approx( 1.f ) );
        CHECK( Roughness( FColour3{ 0.5f / 255.f, 0.f, 0.f }, 1000.f ) == Catch::Approx( 1.f ) );
        CHECK( Roughness( FColour3{ 1.f, 1.f, 1.f }, 98.f ) == Catch::Approx( BlinnPhongExponentToRoughness( 98.f ) ) );
        CHECK( Roughness( FColour3{ 1.f, 1.f, 1.f }, 0.f ) == Catch::Approx( 1.f ) );
    }

    TEST_CASE( "ASE shininess reads AC3D exponents directly and 3ds Max glossiness through its Blinn exponent", "[materials][mesh_import]" )
    {
        using namespace LegacyMaterial;

        // Assimp hands over *MATERIAL_SHINE multiplied by ASSIMP_ASE_SHININESS_SCALE.
        CHECK( AseShininessToExponent( 128.f * ASSIMP_ASE_SHININESS_SCALE ) == Catch::Approx( 128.f ) );
        CHECK( AseShininessToExponent( 12.8f * ASSIMP_ASE_SHININESS_SCALE ) == Catch::Approx( 12.8f ) );
        CHECK( AseShininessToExponent( 0.5f * ASSIMP_ASE_SHININESS_SCALE ) == Catch::Approx( 32.f ) );
        CHECK( AseShininessToExponent( 1.f * ASSIMP_ASE_SHININESS_SCALE ) == Catch::Approx( 1024.f ) );
        CHECK( AseShininessToExponent( 0.f ) == Catch::Approx( 0.f ) );
        CHECK( AseShininessToExponent( -3.f ) == Catch::Approx( 0.f ) );

        // A mid-gloss Max material keeps a visible highlight instead of turning nearly fully rough.
        CHECK( BlinnPhongExponentToRoughness( AseShininessToExponent( 0.5f * ASSIMP_ASE_SHININESS_SCALE ) ) < 0.6f );
    }

    TEST_CASE( "A dimmer Blinn-Phong highlight converts to a rougher surface with the same peak", "[materials][pbr]" )
    {
        using namespace LegacyMaterial;

        // The normalised Blinn-Phong peak is k (n + 8) / (8 pi): half the intensity at n = 92 peaks like white at n = 42.
        CHECK( EffectiveExponent( FColour3{ 0.5f, 0.5f, 0.5f }, 92.f ) == Catch::Approx( 42.f ) );
        CHECK( EffectiveExponent( FColour3{ 1.f, 1.f, 1.f }, 92.f ) == Catch::Approx( 92.f ) );
        // The brightest channel sets the intensity.
        CHECK( EffectiveExponent( FColour3{ 0.f, 0.f, 0.5f }, 92.f ) == Catch::Approx( 42.f ) );
        // A highlight too dim to beat the widest lobe is fully rough; black specular is the limit.
        CHECK( EffectiveExponent( FColour3{ 0.2f, 0.2f, 0.2f }, 20.f ) == Catch::Approx( 0.f ) );
        CHECK( EffectiveExponent( FColour3{ 0.f, 0.f, 0.f }, 1000.f ) == Catch::Approx( 0.f ) );
        CHECK( EffectiveExponent( FColour3{ 1.f, 1.f, 1.f }, -5.f ) == Catch::Approx( 0.f ) );
        // A brighter-than-white highlight cannot raise F0, so it keeps the white lobe instead of sharpening it.
        CHECK( EffectiveExponent( FColour3{ 4.f, 4.f, 4.f }, 92.f ) == Catch::Approx( 92.f ) );

        F32 previous = 2.f;
        for ( const F32 intensity : { 0.f, 0.1f, 0.25f, 0.5f, 0.75f, 1.f } )
        {
            CAPTURE( intensity );
            const F32 roughness = Roughness( FColour3{ intensity, intensity, intensity }, 150.f );
            CHECK( roughness <= previous );
            previous = roughness;
        }
        CHECK( Roughness( FColour3{ 0.5f, 0.5f, 0.5f }, 92.f ) == Catch::Approx( BlinnPhongExponentToRoughness( 42.f ) ) );
    }

    TEST_CASE( "Node XML saved with Blinn-Phong shading loads as metallic-roughness", "[materials]" )
    {
        Material material{ ResourceDescriptor<Material>{ "legacy-xml-test" } };
        XML::Document tree;
        const XML::Node xmlMaterial = tree.root().appendChild( "Material" );
        material.saveToXML( xmlMaterial );

        xmlMaterial.ensureChild( "shadingMode" ).setText( LegacyMaterial::BLINN_PHONG_NAME );
        xmlMaterial.ensureChild( "specular" ).setAttribute( "r", 1.f );
        xmlMaterial.ensureChild( "specular" ).setAttribute( "g", 1.f );
        xmlMaterial.ensureChild( "specular" ).setAttribute( "b", 1.f );
        // The old 0-255 scale: 25.5 is the authored exponent 100.
        xmlMaterial.ensureChild( "specular" ).setAttribute( "a", 25.5f );
        xmlMaterial.ensureChild( "metallic" ).setValue( 0.5f );
        xmlMaterial.ensureChild( "roughness" ).setValue( 0.2f );

        Material loaded{ ResourceDescriptor<Material>{ "legacy-xml-load-test" } };
        loaded.loadFromXML( xmlMaterial );
        CHECK( loaded.properties().shadingMode() == ShadingMode::PBR_MR );
        CHECK( loaded.properties().metallic() == Catch::Approx( 0.f ) );
        CHECK( loaded.properties().roughness() == Catch::Approx( LegacyMaterial::BlinnPhongExponentToRoughness( 100.f ) ) );

        // A black specular colour without a map had no highlight, so the saved roughness and metallic stand.
        // Engine-owned nodes such as water saved their tuned values this way.
        xmlMaterial.ensureChild( "specular" ).setAttribute( "r", 0.f );
        xmlMaterial.ensureChild( "specular" ).setAttribute( "g", 0.f );
        xmlMaterial.ensureChild( "specular" ).setAttribute( "b", 0.f );
        Material tuned{ ResourceDescriptor<Material>{ "legacy-xml-tuned-test" } };
        tuned.loadFromXML( xmlMaterial );
        CHECK( tuned.properties().shadingMode() == ShadingMode::PBR_MR );
        CHECK( tuned.properties().roughness() == Catch::Approx( 0.2f ) );
        CHECK( tuned.properties().metallic() == Catch::Approx( 0.5f ) );

        // Without a saved roughness, no highlight converts to a matte surface.
        XML::Document unsavedRoughness;
        const XML::Node noRoughnessMaterial = unsavedRoughness.root().appendChild( "Material" );
        noRoughnessMaterial.appendChild( "version" ).setValue( xmlMaterial.child( "version" ).value<size_t>( 0u ) );
        noRoughnessMaterial.appendChild( "shadingMode" ).setText( LegacyMaterial::BLINN_PHONG_NAME );
        noRoughnessMaterial.appendChild( "specular" ).setAttribute( "r", 0.f );
        noRoughnessMaterial.child( "specular" ).setAttribute( "g", 0.f );
        noRoughnessMaterial.child( "specular" ).setAttribute( "b", 0.f );
        noRoughnessMaterial.child( "specular" ).setAttribute( "a", 25.5f );
        Material matte{ ResourceDescriptor<Material>{ "legacy-xml-matte-test" } };
        matte.loadFromXML( noRoughnessMaterial );
        CHECK( matte.properties().shadingMode() == ShadingMode::PBR_MR );
        CHECK( matte.properties().roughness() == Catch::Approx( 1.f ) );
        CHECK( matte.properties().metallic() == Catch::Approx( 0.f ) );

        // Saving writes the converted material and drops the shininess.
        XML::Document saved;
        const XML::Node savedMaterial = saved.root().appendChild( "Material" );
        loaded.saveToXML( savedMaterial );
        CHECK( savedMaterial.child( "shadingMode" ).text() == "PBR_MR" );
        CHECK_FALSE( savedMaterial.child( "specular" ).attribute( "a" ).has_value() );

        // A saved specular map scales the intensity by its mean and is not loaded. This map averages 0.5,
        // so white specular at exponent 100 converts to exponent 0.5 * 108 - 8 = 46.
        // The decode cache lives for the whole process and keys on the path, so the map goes in a fresh directory.
        const TemporaryDirectory temporary{ "divide-legacy-specular" };
        const ResourcePath& mapDirectory = temporary._path;
        constexpr std::array<Byte, 8u> halfMeanTexels{ {
            Byte{ 0u },   Byte{ 0u },   Byte{ 0u },   Byte{ 255u },
            Byte{ 255u }, Byte{ 255u }, Byte{ 255u }, Byte{ 255u } } };
        REQUIRE( ImageTools::SaveImage( mapDirectory / "half_mean_specular.png", 2u, 1u, 4u, 4u, false, halfMeanTexels.data(), ImageTools::SaveImageFormat::PNG ) );

        xmlMaterial.ensureChild( "specular" ).setAttribute( "r", 1.f );
        xmlMaterial.ensureChild( "specular" ).setAttribute( "g", 1.f );
        xmlMaterial.ensureChild( "specular" ).setAttribute( "b", 1.f );
        xmlMaterial.ensureChild( "texture" ).ensureChild( "SPECULAR" ).ensureChild( "name" ).setText( "half_mean_specular.png" );
        xmlMaterial.ensureChild( "texture" ).ensureChild( "SPECULAR" ).ensureChild( "path" ).setText( mapDirectory.fileSystemPath().string() );
        Material mapped{ ResourceDescriptor<Material>{ "legacy-xml-specular-map-test" } };
        mapped.loadFromXML( xmlMaterial );
        CHECK( mapped.properties().roughness() == Catch::Approx( LegacyMaterial::BlinnPhongExponentToRoughness( 46.f ) ) );
        CHECK( mapped.getTexture( TextureSlot::SPECULAR ) == INVALID_HANDLE<Texture> );

        // The old importer saved black specular beside a specular map; the map carried the intensity.
        xmlMaterial.ensureChild( "specular" ).setAttribute( "r", 0.f );
        xmlMaterial.ensureChild( "specular" ).setAttribute( "g", 0.f );
        xmlMaterial.ensureChild( "specular" ).setAttribute( "b", 0.f );
        Material blackWithMap{ ResourceDescriptor<Material>{ "legacy-xml-black-specular-map-test" } };
        blackWithMap.loadFromXML( xmlMaterial );
        CHECK( blackWithMap.properties().roughness() == Catch::Approx( LegacyMaterial::BlinnPhongExponentToRoughness( 46.f ) ) );
    }

    TEST_CASE( "An unreadable saved legacy specular map warns once and leaves the intensity unscaled", "[materials]" )
    {
        platformInitRunListener::PlatformInit();
        const platformInitRunListener::LocalizationScope localization{};
        const ConsoleScope console{};

        // The decode cache lives for the whole process, so the map name must be unique to this test.
        static constexpr std::string_view missingMap = "legacy_specular_missing_warn_once_test.png";
        U32 warnings = 0u;
        size_t callbackID = Console::BindConsoleOutput( [&warnings]( const Console::OutputEntry& entry )
        {
            if ( entry._type == Console::EntryType::WARNING && std::string_view{ entry._text.c_str(), entry._text.length() }.find( missingMap ) != std::string_view::npos )
            {
                ++warnings;
            }
        } );
        SCOPE_EXIT
        {
            auto unbound = Console::UnbindConsoleOutput( callbackID );
            DIVIDE_UNUSED( unbound );
        };

        XML::Document tree;
        const XML::Node xmlMaterial = tree.root().appendChild( "Material" );
        {
            XML::Document versionSource;
            const XML::Node savedMaterial = versionSource.root().appendChild( "Material" );
            Material{ ResourceDescriptor<Material>{ "legacy-xml-version-source" } }.saveToXML( savedMaterial );
            xmlMaterial.appendChild( "version" ).setValue( savedMaterial.child( "version" ).value<size_t>( 0u ) );
        }
        xmlMaterial.appendChild( "shadingMode" ).setText( LegacyMaterial::BLINN_PHONG_NAME );
        xmlMaterial.appendChild( "specular" ).setAttribute( "r", 1.f );
        xmlMaterial.child( "specular" ).setAttribute( "g", 1.f );
        xmlMaterial.child( "specular" ).setAttribute( "b", 1.f );
        xmlMaterial.child( "specular" ).setAttribute( "a", 25.5f );
        xmlMaterial.appendChild( "texture" ).appendChild( "SPECULAR" ).appendChild( "name" ).setText( missingMap );
        xmlMaterial.child( "texture" ).child( "SPECULAR" ).appendChild( "path" ).setText( "Assets/Textures/legacymaterials" );

        for ( U8 load = 0u; load < 2u; ++load )
        {
            Material material{ ResourceDescriptor<Material>{ "legacy-xml-missing-specular-map-test" } };
            material.loadFromXML( xmlMaterial );
            CHECK( material.properties().roughness() == Catch::Approx( LegacyMaterial::BlinnPhongExponentToRoughness( 100.f ) ) );
        }
        Console::Flush();
        CHECK( warnings == 1u );
    }

    TEST_CASE( "Specular-glossiness materials keep their specular colour and glossiness through XML", "[materials]" )
    {
        Material material{ ResourceDescriptor<Material>{ "spec-gloss-test" } };
        material.properties().shadingMode( ShadingMode::PBR_SG );
        material.properties().specular( FColour3{ 1.f, 0.71f, 0.29f } );
        material.properties().specGloss( Material::SpecularGlossiness{ 1.f, 0.7f } );

        XML::Document tree;
        const XML::Node xmlMaterial = tree.root().appendChild( "Material" );
        material.saveToXML( xmlMaterial );

        Material loaded{ ResourceDescriptor<Material>{ "spec-gloss-load-test" } };
        loaded.loadFromXML( xmlMaterial );
        CHECK( loaded.properties().shadingMode() == ShadingMode::PBR_SG );
        CHECK( loaded.properties().specular().g == Catch::Approx( 0.71f ) );
        CHECK( loaded.properties().specGloss().y == Catch::Approx( 0.7f ) );
    }

    TEST_CASE( "A material's own occlusion survives an XML round trip", "[materials]" )
    {
        Material material{ ResourceDescriptor<Material>{ "occlusion-xml-test" } };
        material.properties().occlusion( 0.25f );

        XML::Document tree;
        const XML::Node xmlMaterial = tree.root().appendChild( "Material" );
        material.saveToXML( xmlMaterial );

        Material loaded{ ResourceDescriptor<Material>{ "occlusion-xml-load-test" } };
        loaded.loadFromXML( xmlMaterial );
        CHECK( loaded.properties().occlusion() == Catch::Approx( 0.25f ) );
    }

    TEST_CASE( "A material stays unique or shared as it was saved", "[materials]" )
    {
        Material material{ ResourceDescriptor<Material>{ "unique-xml-test" } };
        const bool unique = GENERATE( false, true );
        material.unique( unique );

        XML::Document document;
        const XML::Node xmlMaterial = document.root().appendChild( "Material" );
        material.saveToXML( xmlMaterial );

        Material loaded{ ResourceDescriptor<Material>{ "unique-xml-load-test" } };
        loaded.unique( !unique );
        loaded.loadFromXML( xmlMaterial );
        CHECK( loaded.unique() == unique );
    }

    TEST_CASE( "Specular anti-aliasing compiles into the passes that compute roughness", "[materials][shader]" )
    {
        for ( const bool alphaTested : { false, true } )
        {
            CAPTURE( alphaTested );
            CHECK( MaterialTestAccess::ComputesRoughness( { RenderStage::DISPLAY, RenderPassType::PRE_PASS }, alphaTested ) );
            for ( const RenderPassType pass : { RenderPassType::OIT_PASS, RenderPassType::TRANSPARENCY_PASS } )
            {
                CAPTURE( pass );
                CHECK( MaterialTestAccess::ComputesRoughness( { RenderStage::DISPLAY, pass }, alphaTested ) );
            }
            for ( const RenderStage stage : { RenderStage::REFLECTION, RenderStage::REFRACTION, RenderStage::NODE_PREVIEW } )
            {
                for ( const RenderPassType pass : { RenderPassType::MAIN_PASS, RenderPassType::OIT_PASS, RenderPassType::TRANSPARENCY_PASS } )
                {
                    CAPTURE( stage, pass );
                    CHECK( MaterialTestAccess::ComputesRoughness( { stage, pass }, alphaTested ) );
                }
                // Only the display pre-pass writes roughness to a G-buffer.
                CAPTURE( stage );
                CHECK_FALSE( MaterialTestAccess::ComputesRoughness( { stage, RenderPassType::PRE_PASS }, alphaTested ) );
            }
            for ( const RenderPassType pass : { RenderPassType::PRE_PASS, RenderPassType::MAIN_PASS } )
            {
                CAPTURE( pass );
                CHECK_FALSE( MaterialTestAccess::ComputesRoughness( { RenderStage::SHADOW, pass }, alphaTested ) );
            }
        }
        // The opaque display pass reads the roughness its pre-pass wrote. The alpha-tested depth pass writes none.
        CHECK_FALSE( MaterialTestAccess::ComputesRoughness( { RenderStage::DISPLAY, RenderPassType::MAIN_PASS }, false ) );
        CHECK( MaterialTestAccess::ComputesRoughness( { RenderStage::DISPLAY, RenderPassType::MAIN_PASS }, true ) );
    }

    TEST_CASE( "A render state set by hand survives shader changes while the material computes the rest", "[materials][render_state]" )
    {
        constexpr RenderStagePass colourPass{ RenderStage::REFLECTION, RenderPassType::MAIN_PASS };
        Material material{ ResourceDescriptor<Material>{ "render-state-edit-test" } };
        const RenderStateBlock computed = material.getOrCreateRenderStateBlock( colourPass );
        REQUIRE( computed._zFunc == ComparisonFunction::EQUAL );

        RenderStateBlock edited = computed;
        edited._fillMode = FillMode::WIREFRAME;
        material.setRenderStateBlock( edited, colourPass._stage, colourPass._passType, colourPass._variant );
        CHECK( material.getOrCreateRenderStateBlock( colourPass ) == edited );
        CHECK( ( material.update( 0u ) & to_base( MaterialUpdateResult::NEW_RENDER_STATE ) ) != 0u );
        CHECK( ( material.update( 0u ) & to_base( MaterialUpdateResult::NEW_RENDER_STATE ) ) == 0u );

        // An alpha-tested material writes its own depth. The edit must not hold on to the depth state it was made with.
        material.properties().baseColour( FColour4( 1.f, 1.f, 1.f, 0.5f ) );
        material.properties().alphaTested( true );
        const U32 updateResult = material.update( 0u );
        DIVIDE_UNUSED( updateResult );
        REQUIRE( material.isAlphaTested() );
        REQUIRE_FALSE( material.hasAlphaTestedDepthPass( colourPass._stage ) );
        material.clearRenderStates();
        const RenderStateBlock& alphaTested = material.getOrCreateRenderStateBlock( colourPass );
        CHECK( alphaTested._fillMode == FillMode::WIREFRAME );
        CHECK( alphaTested._zFunc == ComparisonFunction::LEQUAL );
        CHECK( alphaTested._depthWriteEnabled );
        CHECK( material.getOrCreateRenderStateBlock( { RenderStage::SHADOW, RenderPassType::MAIN_PASS } )._fillMode == FillMode::SOLID );

        // Undo sets the computed value again, which leaves nothing to keep
        RenderStateBlock undone = alphaTested;
        undone._fillMode = FillMode::SOLID;
        material.setRenderStateBlock( undone, colourPass._stage, colourPass._passType, colourPass._variant );
        XML::Document saved;
        material.saveToXML( saved.root().appendChild( "Material" ) );
        CHECK_FALSE( saved.root().child( "Material" ).child( "RenderStateEdits" ).valid() );
    }

    TEST_CASE( "A render state set by hand outlives a time when the material computes the same value", "[materials][render_state]" )
    {
        constexpr RenderStagePass colourPass{ RenderStage::DISPLAY, RenderPassType::MAIN_PASS };
        Material material{ ResourceDescriptor<Material>{ "render-state-same-value-test" } };
        RenderStateBlock state = material.getOrCreateRenderStateBlock( colourPass );
        REQUIRE( state._cullMode == CullMode::BACK );
        state._cullMode = CullMode::NONE;
        material.setRenderStateBlock( state, colourPass._stage, colourPass._passType, colourPass._variant );

        material.properties().doubleSided( true );
        material.clearRenderStates();
        state = material.getOrCreateRenderStateBlock( colourPass );
        state._fillMode = FillMode::WIREFRAME;
        material.setRenderStateBlock( state, colourPass._stage, colourPass._passType, colourPass._variant );

        material.properties().doubleSided( false );
        material.clearRenderStates();
        CHECK( material.getOrCreateRenderStateBlock( colourPass )._cullMode == CullMode::NONE );
        CHECK( material.getOrCreateRenderStateBlock( colourPass )._fillMode == FillMode::WIREFRAME );
    }

    TEST_CASE( "Only render states set by hand are saved", "[materials][render_state][xml]" )
    {
        constexpr RenderStagePass colourPass{ RenderStage::DISPLAY, RenderPassType::MAIN_PASS };
        constexpr RenderStagePass shadowPass{ RenderStage::SHADOW, RenderPassType::MAIN_PASS };
        Material material{ ResourceDescriptor<Material>{ "render-state-xml-test" } };
        RenderStateBlock colour = material.getOrCreateRenderStateBlock( colourPass );
        colour._zBias = 1.5f;
        RenderStateBlock shadow = material.getOrCreateRenderStateBlock( shadowPass );
        shadow._cullMode = CullMode::FRONT;
        shadow._colourWrite.b[1] = U8_ZERO;
        material.setRenderStateBlock( colour, colourPass._stage, colourPass._passType );
        material.setRenderStateBlock( shadow, shadowPass._stage, shadowPass._passType, shadowPass._variant );

        XML::Document saved;
        const XML::Node savedMaterial = saved.root().appendChild( "Material" );
        material.saveToXML( savedMaterial );
        const XML::Node firstEdit = savedMaterial.child( "RenderStateEdits" ).firstChild();
        CHECK( firstEdit.child( "zBias" ).value( 0.f ) == 1.5f );
        CHECK_FALSE( firstEdit.child( "zFunc" ).valid() );

        Material loaded{ ResourceDescriptor<Material>{ "render-state-xml-load-test" } };
        loaded.loadFromXML( savedMaterial );
        CHECK( loaded.getOrCreateRenderStateBlock( colourPass ) == colour );
        CHECK( loaded.getOrCreateRenderStateBlock( shadowPass ) == shadow );

        XML::Document resaved;
        loaded.saveToXML( resaved.root().appendChild( "Material" ) );
        CHECK( resaved.toString( XML::Indent::TAB ) == saved.toString( XML::Indent::TAB ) );

        // Restoring a state without edits drops the ones made since
        XML::Document unedited;
        const XML::Node uneditedMaterial = unedited.root().appendChild( "Material" );
        Material{ ResourceDescriptor<Material>{ "render-state-xml-plain-test" } }.saveToXML( uneditedMaterial );
        loaded.restoreFromXML( uneditedMaterial );
        CHECK( loaded.getOrCreateRenderStateBlock( colourPass )._zBias == 0.f );
    }

    TEST_CASE( "States that older scenes saved for every pass do not count as set by hand", "[materials][render_state][xml]" )
    {
        XML::Document old;
        REQUIRE( old.parse( "<Material><version>1</version>"
                            "<RenderStates><State index=\"0\"><cullMode>FRONT</cullMode><zFunc>ALWAYS</zFunc></State></RenderStates>"
                            "<RenderStateIndex><PerStagePass index=\"0\" stage=\"0\" pass=\"1\" variant=\"0\"/></RenderStateIndex>"
                            "<RenderStateEdits><Edit stage=\"UNKNOWN\" pass=\"MAIN_PASS\" variant=\"0\"><cullMode>FRONT</cullMode></Edit>"
                            "<Edit stage=\"DISPLAY\" pass=\"MAIN_PASS\" variant=\"0\"><cullMode>SIDEWAYS</cullMode></Edit></RenderStateEdits>"
                            "</Material>", XML::Whitespace::KEEP, "older material" ) );
        Material material{ ResourceDescriptor<Material>{ "render-state-older-xml-test" } };
        const RenderStagePass colourPass{ RenderStage::DISPLAY, RenderPassType::MAIN_PASS };
        const RenderStateBlock computed = material.getOrCreateRenderStateBlock( colourPass );
        material.loadFromXML( old.root().child( "Material" ) );
        CHECK( material.getOrCreateRenderStateBlock( colourPass ) == computed );
    }

    TEST_CASE( "Alpha-to-coverage is limited to multisampled targets of alpha-tested passes", "[materials][alpha_test]" )
    {
        Configuration config{};
        config.rendering.MSAASamples = 4u;
        config.rendering.shadowMapping.csm.MSAASamples = 2u;
        config.rendering.shadowMapping.spot.MSAASamples = 0u;

        const auto usesCoverage = [&config]( const RenderStagePass pass, const bool depthFirst = true )
        {
            return MaterialTestAccess::AlphaToCoverageTarget( pass, depthFirst, config );
        };
        const auto shadowPass = []( const ShadowType type )
        {
            return RenderStagePass{ RenderStage::SHADOW, RenderPassType::MAIN_PASS, 0u, static_cast<RenderStagePass::VariantType>( type ) };
        };

        // The depth pass picks the samples. The colour pass tests against them and must not thin them again.
        CHECK( usesCoverage( { RenderStage::DISPLAY, RenderPassType::PRE_PASS } ) );
        for ( const RenderPassType pass : { RenderPassType::MAIN_PASS, RenderPassType::OIT_PASS, RenderPassType::TRANSPARENCY_PASS } )
        {
            CAPTURE( pass );
            CHECK_FALSE( usesCoverage( { RenderStage::DISPLAY, pass } ) );
        }
        // A material without a depth pass of its own picks them while it writes colour
        CHECK( usesCoverage( { RenderStage::DISPLAY, RenderPassType::MAIN_PASS }, false ) );
        CHECK_FALSE( usesCoverage( { RenderStage::DISPLAY, RenderPassType::PRE_PASS }, false ) );
        for ( const RenderStage stage : { RenderStage::REFLECTION, RenderStage::REFRACTION, RenderStage::NODE_PREVIEW } )
        {
            CAPTURE( stage );
            CHECK_FALSE( usesCoverage( { stage, RenderPassType::MAIN_PASS } ) );
        }
        CHECK( usesCoverage( shadowPass( ShadowType::CSM ) ) );
        CHECK_FALSE( usesCoverage( shadowPass( ShadowType::SINGLE ) ) );
        CHECK_FALSE( usesCoverage( shadowPass( ShadowType::CUBEMAP ) ) );
        // World AO renders into its own single-sampled depth maps, whatever the cascades use.
        CHECK_FALSE( usesCoverage( ShadowMap::WorldAOStagePass() ) );

        config.rendering.MSAASamples = 0u;
        config.rendering.shadowMapping.csm.MSAASamples = 0u;
        config.rendering.shadowMapping.spot.MSAASamples = 2u;
        CHECK_FALSE( usesCoverage( { RenderStage::DISPLAY, RenderPassType::PRE_PASS } ) );
        CHECK_FALSE( usesCoverage( { RenderStage::DISPLAY, RenderPassType::MAIN_PASS }, false ) );
        CHECK_FALSE( usesCoverage( shadowPass( ShadowType::CSM ) ) );
        CHECK( usesCoverage( shadowPass( ShadowType::SINGLE ) ) );
    }

    TEST_CASE( "Transmission makes a material translucent unless it is alpha tested", "[materials][transparency][transmission]" )
    {
        Material material{ ResourceDescriptor<Material>{ "transmission-transparency-test" } };
        auto ret = material.update( 0u );
        DIVIDE_UNUSED( ret );
        CHECK( material.properties().translucencySource() == TranslucencySource::COUNT );

        material.properties().transmission( 0.5f );
        ret = material.update( 0u );
        CHECK( material.properties().translucencySource() == TranslucencySource::ALBEDO_COLOUR );
        CHECK( material.hasTransparency() );

        material.properties().alphaTested( true );
        ret = material.update( 0u );
        CHECK( material.properties().translucencySource() == TranslucencySource::COUNT );

        // An opaque material (transparency off) still blends through transmission alone
        material.properties().alphaTested( false );
        material.properties().toggleTransparency( false );
        ret = material.update( 0u );
        CHECK( material.properties().translucencySource() == TranslucencySource::ALBEDO_COLOUR );
        CHECK( material.hasTransparency() );
        CHECK_FALSE( material.isAlphaTested() );

        material.properties().transmission( 0.f );
        ret = material.update( 0u );
        CHECK( material.properties().translucencySource() == TranslucencySource::COUNT );
        CHECK_FALSE( material.hasTransparency() );
    }

    TEST_CASE( "A content-driven cutout that turns out not to be one picks up its transmission on the next update", "[materials][transparency][transmission]" )
    {
        Material material{ ResourceDescriptor<Material>{ "transmission-content-alpha-test" } };
        material.properties().transmission( 0.5f );
        material.properties().alphaTested( true );
        material.properties().alphaModeFromContent( true );

        // Nothing in the content cuts, so this update clears the alpha test. Transmission was skipped while it was set
        auto ret = material.update( 0u );
        DIVIDE_UNUSED( ret );
        CHECK_FALSE( material.properties().overrides().alphaTested() );
        CHECK( material.properties().transparencyUpdated() );

        ret = material.update( 0u );
        CHECK( material.properties().translucencySource() == TranslucencySource::ALBEDO_COLOUR );
        CHECK( material.hasTransparency() );
    }

    TEST_CASE( "Material runtime alpha updates preserve pending shader changes", "[materials][transparency][render_smoke]" )
    {
        Material material{ ResourceDescriptor<Material>{ "transparency-dirty-test" } };
        auto ret = material.update( 0u );
        DIVIDE_UNUSED( ret );
        material.properties().isStatic( true );
        material.properties().baseColour( DefaultColours::WHITE );
        const U32 pendingUpdate = material.update( 0u );
        CHECK( ( pendingUpdate & to_base( MaterialUpdateResult::NEW_SHADER ) ) != 0u );

        material.properties().baseColour( FColour4( 1.f, 1.f, 1.f, 0.5f ) );
        material.setTextureOperation( TextureSlot::UNIT0, TextureOperation::REPLACE );
        CHECK( material.properties().transparencyUpdated() );
        ret = material.update( 0u );
        DIVIDE_UNUSED( ret );
        CHECK( material.properties().translucencySource() == TranslucencySource::ALBEDO_COLOUR );

        material.properties().ignoreTexDiffuseAlpha( true );
        CHECK( material.properties().transparencyUpdated() );
        ret = material.update( 0u );
        DIVIDE_UNUSED( ret );
        CHECK_FALSE( material.properties().transparencyUpdated() );
    }

    TEST_CASE( "Missing common textures pack disabled runtime operations", "[materials][transparency][render_smoke]" )
    {
        Material material{ ResourceDescriptor<Material>{ "missing-operations-test" } };
        material.setTextureOperation( TextureSlot::UNIT0, TextureOperation::REPLACE );
        material.setTextureOperation( TextureSlot::OPACITY, TextureOperation::MULTIPLY );
        NodeMaterialData data{};
        material.getData( 0u, data );
        CHECK( Util::UNPACK_UNORM4x8_U8( data._textureOperations.x ).x == to_U8( TextureOperation::NONE ) );
        CHECK( Util::UNPACK_UNORM4x8_U8( data._textureOperations.y ).w == to_U8( TextureOperation::NONE ) );

        MaterialTestAccess::SetTexturePresence( material, TextureSlot::UNIT0, true );
        MaterialTestAccess::SetTexturePresence( material, TextureSlot::OPACITY, true );
        SCOPE_EXIT
        {
            MaterialTestAccess::SetTexturePresence( material, TextureSlot::UNIT0, false );
            MaterialTestAccess::SetTexturePresence( material, TextureSlot::OPACITY, false );
        };
        material.getData( 0u, data );
        CHECK( Util::UNPACK_UNORM4x8_U8( data._textureOperations.x ).x == to_U8( TextureOperation::REPLACE ) );
        CHECK( Util::UNPACK_UNORM4x8_U8( data._textureOperations.y ).w == to_U8( TextureOperation::MULTIPLY ) );
    }

    TEST_CASE( "A material without a stated alpha mode cuts out binary texture alpha and blends the rest", "[materials][transparency][alpha_test]" )
    {
        MaterialTestAccess::TransparencyInputs inputs{};
        inputs._albedoHasTransparency = true;
        inputs._opacityUsesAlpha = true;

        CHECK( MaterialTestAccess::AlphaTestedFromContent( TranslucencySource::ALBEDO_TEX, inputs ) );
        CHECK( MaterialTestAccess::AlphaTestedFromContent( TranslucencySource::OPACITY_MAP_A, inputs ) );

        inputs._albedoHasTranslucency = true;
        CHECK_FALSE( MaterialTestAccess::AlphaTestedFromContent( TranslucencySource::ALBEDO_TEX, inputs ) );
        CHECK( MaterialTestAccess::AlphaTestedFromContent( TranslucencySource::OPACITY_MAP_A, inputs ) );

        inputs._opacityHasTranslucency = true;
        CHECK_FALSE( MaterialTestAccess::AlphaTestedFromContent( TranslucencySource::OPACITY_MAP_A, inputs ) );

        inputs = {};
        for ( const TranslucencySource source : { TranslucencySource::ALBEDO_COLOUR, TranslucencySource::OPACITY_MAP_R, TranslucencySource::COUNT } )
        {
            CAPTURE( to_base( source ) );
            CHECK_FALSE( MaterialTestAccess::AlphaTestedFromContent( source, inputs ) );
        }
    }

    TEST_CASE( "Content-driven alpha mode replaces the alpha-tested override until it is turned off", "[materials][transparency][alpha_test]" )
    {
        Material material{ ResourceDescriptor<Material>{ "alpha-mode-from-content-test" } };
        material.properties().baseColour( FColour4( 1.f, 1.f, 1.f, 0.5f ) );
        material.properties().alphaTested( true );
        auto ret = material.update( 0u );
        DIVIDE_UNUSED( ret );
        REQUIRE( material.hasTransparency() );
        CHECK( material.isAlphaTested() );

        material.properties().alphaModeFromContent( true );
        CHECK( material.properties().transparencyUpdated() );
        ret = material.update( 0u );
        DIVIDE_UNUSED( ret );
        CHECK( material.properties().translucencySource() == TranslucencySource::ALBEDO_COLOUR );
        CHECK_FALSE( material.isAlphaTested() );

        // An explicit choice, such as vegetation marking leaf cards as cutouts, ends the content-driven mode
        material.properties().alphaTested( true );
        CHECK_FALSE( material.properties().overrides().alphaModeFromContent() );
        material.properties().baseColour( FColour4( 1.f, 1.f, 1.f, 0.25f ) );
        ret = material.update( 0u );
        DIVIDE_UNUSED( ret );
        CHECK( material.isAlphaTested() );
    }

    TEST_CASE( "Material factors reach the GPU unclamped", "[materials][render_smoke]" )
    {
        Material material{ ResourceDescriptor<Material>{ "material-factors-test" } };
        NodeMaterialData data{};
        material.getData( 0u, data );
        CHECK( data._factors.x == 1.f );
        CHECK( data._factors.y == 1.f );
        CHECK( data._factors.z == Config::ALPHA_DISCARD_THRESHOLD );

        material.properties().normalScale( -2.5f );
        material.properties().occlusionStrength( 1.75f );
        material.properties().alphaCutoff( 0.f );
        material.getData( 7u, data );
        CHECK( data._factors.x == -2.5f );
        CHECK( data._factors.y == 1.75f );
        CHECK( data._factors.z == 0.f );
        CHECK( data._data.w == 7u );
    }

    TEST_CASE( "Materials that differ only in their factors get their own GPU slot", "[materials][render_smoke]" )
    {
        NodeMaterialData base{};
        base._factors = { 1.f, 1.f, 0.5f, 0.f };
        const size_t baseHash = HashMaterialData( base );

        for ( U8 component = 0u; component < 3u; ++component )
        {
            NodeMaterialData changed = base;
            // Smaller than the 1/255 step the colour members are hashed at
            changed._factors[component] += 0.001f;
            CHECK( HashMaterialData( changed ) != baseHash );
        }

        CHECK( HashMaterialData( base ) == baseHash );
    }

    TEST_CASE( "Materials that differ only in HDR emissive channels get distinct hashes", "[materials][render_smoke]" )
    {
        NodeMaterialData base{};
        base._emissiveAndParallax = { 1.f, 0.f, 0.f, 0.f };
        const size_t baseHash = HashMaterialData( base );

        for ( U8 component = 0u; component < 3u; ++component )
        {
            NodeMaterialData smallDelta = base;
            smallDelta._emissiveAndParallax[component] += 0.001f;
            CHECK( HashMaterialData( smallDelta ) != baseHash );
        }

        NodeMaterialData largeA{};
        largeA._emissiveAndParallax = { 2e36f, 0.f, 0.f, 0.f };
        NodeMaterialData largeB{};
        largeB._emissiveAndParallax = { 3e36f, 0.f, 0.f, 0.f };
        CHECK( HashMaterialData( largeA ) != HashMaterialData( largeB ) );
    }

    TEST_CASE( "Material shader readiness distinguishes pending, ready and failed states", "[materials][resources][startup]" )
    {
        for ( const ResourceState state : { ResourceState::RES_CREATED, ResourceState::RES_LOADING, ResourceState::RES_THREAD_LOADED } )
        {
            CHECK( ClassifyShaderResource( state ) == ShaderResourceStatus::PENDING );
        }
        CHECK( ClassifyShaderResource( ResourceState::RES_LOADED ) == ShaderResourceStatus::READY );
        for ( const ResourceState state : { ResourceState::RES_UNKNOWN, ResourceState::RES_THREAD_LOAD_FAILED,
                                           ResourceState::RES_LOAD_FAILED, ResourceState::RES_UNLOADING, ResourceState::COUNT } )
        {
            CHECK( ClassifyShaderResource( state ) == ShaderResourceStatus::FAILED );
        }

        ShaderProgramInfo info{};
        info._shaderCompStage = ShaderBuildStage::COMPUTED;
        CHECK( info.updateReadiness( ResourceState::RES_LOADING, 23 ) == ShaderResourceStatus::PENDING );
        CHECK( info._shaderCompStage.load() == ShaderBuildStage::COMPUTED );
        CHECK_FALSE( info.takeReadyNotification() );
        CHECK( info.updateReadiness( ResourceState::RES_LOADED, 23 ) == ShaderResourceStatus::READY );
        CHECK( info._shaderCompStage.load() == ShaderBuildStage::READY );
        CHECK( info._shaderKeyCache == 23 );
        CHECK( info.takeReadyNotification() );
        CHECK_FALSE( info.takeReadyNotification() );

        info._shaderCompStage = ShaderBuildStage::COMPUTED;
        CHECK( info.updateReadiness( ResourceState::RES_THREAD_LOAD_FAILED, I64_LOWEST ) == ShaderResourceStatus::FAILED );
        CHECK( info._shaderCompStage.load() == ShaderBuildStage::FAILED );
        CHECK( info._shaderKeyCache == I64_LOWEST );
        CHECK_FALSE( info.takeReadyNotification() );
    }

    TEST_CASE( "Material shader inspection preserves the render-ready notification", "[materials][startup]" )
    {
        Material material{ ResourceDescriptor<Material>{ "readiness-test" } };
        auto ret = material.update( 0u );
        DIVIDE_UNUSED( ret );
        const RenderStagePass pass{ RenderStage::DISPLAY, RenderPassType::MAIN_PASS };
        ShaderProgramInfo& info = MaterialTestAccess::Slot( material, pass );
        CHECK_FALSE( material.shaderRequested( pass ) );
        CHECK( material.computeAndGetProgramHandle( pass ) == INVALID_HANDLE<ShaderProgram> );
        CHECK( material.shaderRequested( pass ) );
        CHECK( material.shaderPending( pass ) );
        const Handle<ShaderProgram> testHandle{ ._generation = 0u, ._index = 0u };
        info._shaderRef = testHandle;
        SCOPE_EXIT
        {
            info._shaderRef = INVALID_HANDLE<ShaderProgram>;
        };
        info._shaderCompStage = ShaderBuildStage::COMPUTED;
        REQUIRE( info.updateReadiness( ResourceState::RES_LOADED, 17 ) == ShaderResourceStatus::READY );

        CHECK( material.computeAndGetProgramHandle( pass ) == testHandle );
        bool justFinished = false;
        CHECK( material.canDraw( pass, justFinished ) );
        CHECK( justFinished );
        CHECK( material.canDraw( pass, justFinished ) );
        CHECK_FALSE( justFinished );
    }

    TEST_CASE( "A global shader rebuild stops every material drawing its old program until its own update", "[materials][startup]" )
    {
        const RenderStagePass pass{ RenderStage::DISPLAY, RenderPassType::MAIN_PASS };
        Material first{ ResourceDescriptor<Material>{ "epoch-first-test" } };
        Material second{ ResourceDescriptor<Material>{ "epoch-second-test" } };
        for ( Material* material : { &first, &second } )
        {
            auto ret = material->update( 0u );
            DIVIDE_UNUSED( ret );
            ShaderProgramInfo& info = MaterialTestAccess::Slot( *material, pass );
            info._shaderRef = Handle<ShaderProgram>{ ._generation = 0u, ._index = 0u };
            info._shaderCompStage = ShaderBuildStage::READY;
        }
        SCOPE_EXIT
        {
            MaterialTestAccess::Slot( first, pass )._shaderRef = INVALID_HANDLE<ShaderProgram>;
            MaterialTestAccess::Slot( second, pass )._shaderRef = INVALID_HANDLE<ShaderProgram>;
        };

        bool justFinished = false;
        REQUIRE( first.canDraw( pass, justFinished ) );
        REQUIRE( second.canDraw( pass, justFinished ) );
        REQUIRE_FALSE( first.shaderPending( pass ) );
        REQUIRE_FALSE( second.shaderPending( pass ) );

        Material::RecomputeShaders();
        CHECK_FALSE( first.canDraw( pass, justFinished ) );
        CHECK_FALSE( second.canDraw( pass, justFinished ) );
        // Cached passes wait for materials that report pending shaders
        CHECK( first.shaderPending( pass ) );
        CHECK( second.shaderPending( pass ) );

        // One material's update does not clear the request for another that updates later
        CHECK( ( first.update( 0u ) & to_base( MaterialUpdateResult::NEW_SHADER ) ) != 0u );
        CHECK( MaterialTestAccess::Slot( first, pass )._shaderCompStage.load() == ShaderBuildStage::REQUESTED );
        CHECK( ( second.update( 0u ) & to_base( MaterialUpdateResult::NEW_SHADER ) ) != 0u );
        CHECK( ( first.update( 0u ) & to_base( MaterialUpdateResult::NEW_SHADER ) ) == 0u );
    }

    TEST_CASE( "Material debug views draw with a dedicated program once it is ready", "[materials][startup]" )
    {
        Material material{ ResourceDescriptor<Material>{ "debug-view-test" } };
        auto ret = material.update( 0u );
        DIVIDE_UNUSED( ret );
        SCOPE_EXIT
        {
            Material::SelectDebugView( MaterialDebugFlag::COUNT );
        };

        const RenderStagePass colourPass{ RenderStage::DISPLAY, RenderPassType::MAIN_PASS };
        const RenderStagePass prePass{ RenderStage::DISPLAY, RenderPassType::PRE_PASS };
        const Handle<ShaderProgram> mainHandle{ ._generation = 0u, ._index = 0u };
        const Handle<ShaderProgram> debugHandle{ ._generation = 0u, ._index = 1u };
        const Handle<ShaderProgram> depthHandle{ ._generation = 0u, ._index = 2u };

        ShaderProgramInfo& mainInfo = MaterialTestAccess::Slot( material, colourPass );
        ShaderProgramInfo& depthInfo = MaterialTestAccess::Slot( material, prePass );
        ShaderProgramInfo& debugInfo = MaterialTestAccess::DebugSlot( material, colourPass );
        SCOPE_EXIT
        {
            mainInfo._shaderRef = INVALID_HANDLE<ShaderProgram>;
            depthInfo._shaderRef = INVALID_HANDLE<ShaderProgram>;
            debugInfo._shaderRef = INVALID_HANDLE<ShaderProgram>;
        };
        mainInfo._shaderRef = mainHandle;
        mainInfo._shaderCompStage = ShaderBuildStage::READY;
        depthInfo._shaderRef = depthHandle;
        depthInfo._shaderCompStage = ShaderBuildStage::READY;

        // Normal rendering never builds the debug program
        bool justFinished = false;
        REQUIRE( material.canDraw( colourPass, justFinished ) );
        CHECK( material.getProgramHandle( colourPass ) == mainHandle );
        CHECK( debugInfo._shaderCompStage.load() == ShaderBuildStage::COUNT );

        // Views drawn by post-processing keep the main program
        Material::SelectDebugView( MaterialDebugFlag::SSR );
        REQUIRE( material.canDraw( colourPass, justFinished ) );
        CHECK( material.getProgramHandle( colourPass ) == mainHandle );
        CHECK( debugInfo._shaderCompStage.load() == ShaderBuildStage::COUNT );

        // A material view requests the debug program and keeps drawing with the main one until it is ready
        Material::SelectDebugView( MaterialDebugFlag::ALBEDO );
        CHECK( material.canDraw( colourPass, justFinished ) );
        CHECK( material.getProgramHandle( colourPass ) == mainHandle );
        CHECK( debugInfo._shaderCompStage.load() != ShaderBuildStage::COUNT );
        CHECK_FALSE( material.shaderPending( colourPass ) );

        Material::SelectDebugView( MaterialDebugFlag::LIGHTING );
        CHECK( material.canDraw( colourPass, justFinished ) );
        CHECK( material.getProgramHandle( colourPass ) == mainHandle );
        Material::SelectDebugView( MaterialDebugFlag::ALBEDO );
        CHECK( material.canDraw( colourPass, justFinished ) );
        CHECK( material.getProgramHandle( colourPass ) == mainHandle );

        debugInfo._shaderRef = debugHandle;
        debugInfo._shaderCompStage = ShaderBuildStage::COMPUTED;
        REQUIRE( debugInfo.updateReadiness( ResourceState::RES_LOADED, 29 ) == ShaderResourceStatus::READY );
        CHECK( material.canDraw( colourPass, justFinished ) );
        CHECK( justFinished );
        CHECK( material.getProgramHandle( colourPass ) == debugHandle );

        // Depth passes never use the debug program
        REQUIRE( material.canDraw( prePass, justFinished ) );
        CHECK( material.getProgramHandle( prePass ) == depthHandle );

        Material::SelectDebugView( MaterialDebugFlag::LIGHTING );
        CHECK( material.getProgramHandle( colourPass ) == mainHandle );
        CHECK( material.canDraw( colourPass, justFinished ) );
        CHECK( material.getProgramHandle( colourPass ) == mainHandle );
        Material::SelectDebugView( MaterialDebugFlag::ALBEDO );
        CHECK( material.canDraw( colourPass, justFinished ) );
        CHECK( material.getProgramHandle( colourPass ) == mainHandle );
        CHECK( debugInfo._shaderRef == debugHandle );
        CHECK( debugInfo._shaderCompStage == ShaderBuildStage::COMPUTED );
        REQUIRE( debugInfo.updateReadiness( ResourceState::RES_LOADED, 29 ) == ShaderResourceStatus::READY );
        CHECK( material.canDraw( colourPass, justFinished ) );
        CHECK( justFinished );
        CHECK( material.getProgramHandle( colourPass ) == debugHandle );

        // Clearing the view returns to the main program without rebuilding it
        Material::SelectDebugView( MaterialDebugFlag::COUNT );
        CHECK( material.getProgramHandle( colourPass ) == mainHandle );
        CHECK( mainInfo._shaderCompStage.load() == ShaderBuildStage::READY );
    }

    TEST_CASE( "A debug view of one material leaves the others alone", "[materials][startup]" )
    {
        Material shown{ ResourceDescriptor<Material>{ "single-view-test" } };
        Material other{ ResourceDescriptor<Material>{ "no-view-test" } };
        U32 ret = shown.update( 0u );
        ret |= other.update( 0u );
        DIVIDE_UNUSED( ret );
        SCOPE_EXIT
        {
            Material::ClearDebugViews();
            Material::SelectDebugView( MaterialDebugFlag::COUNT );
        };

        const RenderStagePass colourPass{ RenderStage::DISPLAY, RenderPassType::MAIN_PASS };
        const RenderStagePass prePass{ RenderStage::DISPLAY, RenderPassType::PRE_PASS };
        const Handle<ShaderProgram> mainHandle{ ._generation = 0u, ._index = 0u };
        const Handle<ShaderProgram> debugHandle{ ._generation = 0u, ._index = 1u };
        const std::array<ShaderProgramInfo*, 6u> slots
        {
            &MaterialTestAccess::Slot( shown, colourPass ),
            &MaterialTestAccess::Slot( shown, prePass ),
            &MaterialTestAccess::Slot( other, colourPass ),
            &MaterialTestAccess::Slot( other, prePass ),
            &MaterialTestAccess::DebugSlot( shown, colourPass ),
            &MaterialTestAccess::DebugSlot( other, colourPass )
        };
        SCOPE_EXIT
        {
            for ( ShaderProgramInfo* const slot : slots )
            {
                slot->_shaderRef = INVALID_HANDLE<ShaderProgram>;
            }
        };
        for ( size_t i = 0u; i < slots.size(); ++i )
        {
            slots[i]->_shaderRef = i < 4u ? mainHandle : debugHandle;
            slots[i]->_shaderCompStage = ShaderBuildStage::READY;
        }

        MaterialTestAccess::DebugSlotView( shown, colourPass, MaterialDebugFlag::ROUGHNESS );

        CHECK_FALSE( Material::HasDebugViews() );
        CHECK( shown.getProgramHandle( colourPass ) == mainHandle );

        shown.debugView( MaterialDebugFlag::ROUGHNESS );
        CHECK( Material::HasDebugViews() );
        CHECK( shown.getProgramHandle( colourPass ) == debugHandle );
        CHECK( shown.getProgramHandle( prePass ) == mainHandle );
        CHECK( other.getProgramHandle( colourPass ) == mainHandle );

        // A view of the whole scene wins, also one that post-processing draws
        for ( const MaterialDebugFlag view : { MaterialDebugFlag::LIGHTING, MaterialDebugFlag::SSR } )
        {
            Material::SelectDebugView( view );
            CHECK( shown.getProgramHandle( colourPass ) == mainHandle );
        }
        MaterialTestAccess::DebugSlotView( other, colourPass, MaterialDebugFlag::LIGHTING );
        Material::SelectDebugView( MaterialDebugFlag::LIGHTING );
        CHECK( other.getProgramHandle( colourPass ) == debugHandle );
        Material::SelectDebugView( MaterialDebugFlag::COUNT );
        CHECK( shown.getProgramHandle( colourPass ) == debugHandle );
        CHECK( other.getProgramHandle( colourPass ) == mainHandle );

        // Views that need the whole picture turn the material's view off instead
        for ( const MaterialDebugFlag view : { MaterialDebugFlag::SSR, MaterialDebugFlag::VOLUMETRIC_SCATTERING } )
        {
            shown.debugView( MaterialDebugFlag::ROUGHNESS );
            shown.debugView( view );
            CHECK( shown.debugView() == MaterialDebugFlag::COUNT );
            CHECK( shown.getProgramHandle( colourPass ) == mainHandle );
        }

        shown.debugView( MaterialDebugFlag::NORMALS );
        other.debugView( MaterialDebugFlag::ALBEDO );
        Material::ClearDebugViews();
        CHECK_FALSE( Material::HasDebugViews() );
        CHECK( shown.getProgramHandle( colourPass ) == mainHandle );
        CHECK( other.getProgramHandle( colourPass ) == mainHandle );

        shown.debugView( MaterialDebugFlag::NORMALS );
        CHECK( shown.debugView() == MaterialDebugFlag::NORMALS );
        CHECK( other.debugView() == MaterialDebugFlag::COUNT );
    }

    TEST_CASE( "A smoke run in a view waits while the main program builds, before its debug program is requested", "[materials][startup]" )
    {
        Material material{ ResourceDescriptor<Material>{ "required-view-test" } };
        auto ret = material.update( 0u );
        DIVIDE_UNUSED( ret );
        SCOPE_EXIT
        {
            Material::OnStartup( MaterialDebugFlag::COUNT, nullptr );
        };

        const RenderStagePass colourPass{ RenderStage::DISPLAY, RenderPassType::MAIN_PASS };
        const RenderStagePass prePass{ RenderStage::DISPLAY, RenderPassType::PRE_PASS };
        ShaderProgramInfo& mainInfo = MaterialTestAccess::Slot( material, colourPass );
        const ShaderProgramInfo& debugInfo = MaterialTestAccess::DebugSlot( material, colourPass );

        mainInfo._shaderCompStage = ShaderBuildStage::QUEUED;
        REQUIRE( debugInfo._shaderCompStage.load() == ShaderBuildStage::COUNT );
        CHECK_FALSE( MaterialTestAccess::RequiredViewPending( material, colourPass ) );

        Material::OnStartup( MaterialDebugFlag::ALBEDO,
                             []( Material::DebugViewStatus ) noexcept
                             {
                             } );
        CHECK( MaterialTestAccess::RequiredViewPending( material, colourPass ) );
        CHECK_FALSE( MaterialTestAccess::RequiredViewPending( material, prePass ) );

        // A failed main program never draws, so the run does not wait for it
        mainInfo._shaderCompStage = ShaderBuildStage::FAILED;
        CHECK_FALSE( MaterialTestAccess::RequiredViewPending( material, colourPass ) );
    }

    TEST_CASE( "Material skips a missing shader and reports failure without waiting", "[materials][startup]" )
    {
        platformInitRunListener::PlatformInit();
        const platformInitRunListener::LocalizationScope localization{};
        Material material{ ResourceDescriptor<Material>{ "missing-shader-test" } };
        auto ret = material.update( 0u );
        DIVIDE_UNUSED( ret );
        const RenderStagePass pass{ RenderStage::DISPLAY, RenderPassType::MAIN_PASS };
        ShaderProgramInfo& info = MaterialTestAccess::Slot( material, pass );
        info._shaderCompStage = ShaderBuildStage::COMPUTED;

        bool justFinished = true;
        CHECK_FALSE( material.canDraw( pass, justFinished ) );
        CHECK_FALSE( justFinished );
        CHECK( info._shaderCompStage.load() == ShaderBuildStage::FAILED );
        CHECK_FALSE( material.shaderPending( pass ) );
    }

    TEST_CASE( "Material defers a stale shader when instancing changes", "[materials][instancing][startup]" )
    {
        Material material{ ResourceDescriptor<Material>{ "instancing-readiness-test" } };
        auto ret = material.update( 0u );
        DIVIDE_UNUSED( ret );
        const RenderStagePass pass{ RenderStage::SHADOW, RenderPassType::MAIN_PASS };
        ShaderProgramInfo& info = MaterialTestAccess::Slot( material, pass );
        info._shaderRef = Handle<ShaderProgram>{ ._generation = 0u, ._index = 0u };
        SCOPE_EXIT
        {
            info._shaderRef = INVALID_HANDLE<ShaderProgram>;
        };
        info._shaderCompStage = ShaderBuildStage::READY;

        bool justFinished = true;
        REQUIRE( material.canDraw( pass, justFinished ) );
        CHECK_FALSE( material.shaderPending( pass ) );

        material.properties().isInstanced( true );
        justFinished = true;
        CHECK_FALSE( material.canDraw( pass, justFinished ) );
        CHECK_FALSE( justFinished );
        CHECK( material.shaderPending( pass ) );
        CHECK( info._shaderCompStage.load() == ShaderBuildStage::READY );

        const U32 update = material.update( 0u );
        CHECK( (update & to_base( MaterialUpdateResult::NEW_SHADER )) != 0u );
        CHECK( info._shaderCompStage.load() == ShaderBuildStage::REQUESTED );
        CHECK( material.shaderPending( pass ) );

        info._shaderCompStage = ShaderBuildStage::COMPUTED;
        REQUIRE( info.updateReadiness( ResourceState::RES_LOADED, 17 ) == ShaderResourceStatus::READY );
        CHECK( material.canDraw( pass, justFinished ) );
        CHECK( justFinished );
        CHECK_FALSE( material.shaderPending( pass ) );
    }

    TEST_CASE( "Cloning a pending material shader requests a fresh slot", "[materials][resources][startup]" )
    {
        for ( const ShaderBuildStage stage : { ShaderBuildStage::REQUESTED, ShaderBuildStage::QUEUED, ShaderBuildStage::COMPUTED } )
        {
            ShaderProgramInfo source{};
            source._shaderCompStage = stage;
            const ShaderProgramInfo clone = source.clone();
            CHECK( clone._shaderCompStage.load() == ShaderBuildStage::REQUESTED );
            CHECK( clone._shaderRef == INVALID_HANDLE<ShaderProgram> );
        }
    }

    TEST_CASE( "Shader info keeps its atomic state across moves and clones", "[materials][resources][startup]" )
    {
        ShaderProgramInfo source{};
        source._shaderCompStage = ShaderBuildStage::COMPUTED;
        REQUIRE( source.updateReadiness( ResourceState::RES_LOADED, 41 ) == ShaderResourceStatus::READY );
        source._fallbackTextureSlots = 3u;

        ShaderProgramInfo moved{ std::move( source ) };
        CHECK( source._shaderCompStage.load() == ShaderBuildStage::COUNT );
        CHECK_FALSE( source.takeReadyNotification() );
        CHECK( source._fallbackTextureSlots.load() == 0u );
        CHECK( moved._shaderCompStage.load() == ShaderBuildStage::READY );
        CHECK( moved._fallbackTextureSlots.load() == 3u );
        CHECK( moved._shaderKeyCache == 41 );
        CHECK( moved.takeReadyNotification() );
        CHECK_FALSE( moved.takeReadyNotification() );
    }

    TEST_CASE( "Material ignores texture assignments that change nothing", "[materials][bindings]" )
    {
        Material material{ ResourceDescriptor<Material>{ "noop-texture-test" } };
        const SamplerDescriptor sampler{};
        CHECK( material.setTexture( TextureSlot::UNIT0, INVALID_HANDLE<Texture>, sampler, TextureOperation::NONE, false ) );
        auto ret = material.update( 0u );
        DIVIDE_UNUSED( ret );

        const U64 revision = material.coverageRevision();
        CHECK( material.setTexture( TextureSlot::UNIT0, INVALID_HANDLE<Texture>, sampler, TextureOperation::REPLACE, true ) );
        CHECK( material.coverageRevision() == revision );
        CHECK_FALSE( material.properties().needsNewShader() );
    }

    TEST_CASE( "A material factor counts as replaced only when the shaders ignore it", "[materials][editor]" )
    {
        Material material{ ResourceDescriptor<Material>{ "factor-replacement-test" } };
        for ( U8 slot = 0u; slot < to_U8( TextureSlot::COUNT ); ++slot )
        {
            CAPTURE( slot );
            CHECK_FALSE( material.textureReplacesFactor( static_cast<TextureSlot>( slot ) ) );
        }

        for ( const TextureSlot slot : { TextureSlot::METALNESS, TextureSlot::ROUGHNESS, TextureSlot::OCCLUSION } )
        {
            CAPTURE( to_base( slot ) );
            MaterialTestAccess::SetTexturePresence( material, slot, true );
            material.setTextureOperation( slot, TextureOperation::NONE );
            CHECK_FALSE( material.textureReplacesFactor( slot ) );
            material.setTextureOperation( slot, TextureOperation::REPLACE );
            CHECK( material.textureReplacesFactor( slot ) );
        }

        MaterialTestAccess::SetTexturePresence( material, TextureSlot::SPECULAR, true );
        material.setTextureOperation( TextureSlot::SPECULAR, TextureOperation::MULTIPLY );
        CHECK_FALSE( material.textureReplacesFactor( TextureSlot::SPECULAR ) );
        material.setTextureOperation( TextureSlot::SPECULAR, TextureOperation::REPLACE );
        CHECK( material.textureReplacesFactor( TextureSlot::SPECULAR ) );

        // Emissive multiplies its texture, and base colour alpha can still drive translucency.
        for ( const TextureSlot slot : { TextureSlot::EMISSIVE, TextureSlot::UNIT0 } )
        {
            CAPTURE( to_base( slot ) );
            MaterialTestAccess::SetTexturePresence( material, slot, true );
            material.setTextureOperation( slot, TextureOperation::REPLACE );
            CHECK_FALSE( material.textureReplacesFactor( slot ) );
        }
    }

    TEST_CASE( "Resource snapshots survive asynchronous completion and deallocation", "[resources][threading][startup]" )
    {
        const bool fail = GENERATE( false, true );
        platformInitRunListener::PlatformInit();
        const platformInitRunListener::LocalizationScope localization{};
        Application app;
        PlatformContext context{ app };
        TaskPool& loader = context.taskPool( TaskPoolType::ASSET_LOADER );
        REQUIRE( loader.init( 1u ) );
        SCOPE_EXIT
        {
            loader.shutdown();
        };
        InitConditionalWait( context );
        ResourceCache::Init( RenderAPI::None, context );
        SCOPE_EXIT
        {
            ResourceCache::Stop();
        };

        GatedResource::s_started = false;
        GatedResource::s_release = false;
        GatedResource::s_timedOut = false;
        ResourceDescriptor<GatedResource> descriptor{ fail ? "snapshot-failure" : "snapshot-success" };
        descriptor.flag( fail );
        descriptor.waitForReady( false );
        std::atomic_uint pending{ 0u };
        Handle<GatedResource> handle = CreateResource( descriptor, pending );
        SCOPE_EXIT
        {
            GatedResource::s_release = true;
            while ( pending.load() != 0u )
            {
                PlatformContextIdleCall();
                std::this_thread::yield();
            }
            DestroyResource( handle, true );
        };
        REQUIRE( handle != INVALID_HANDLE<GatedResource> );
        const Handle<GatedResource> original = handle;

        const auto waitUntil = []( const auto& predicate )
        {
            const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds( 10 );
            while ( !predicate() && std::chrono::steady_clock::now() < deadline )
            {
                PlatformContextIdleCall();
                std::this_thread::yield();
            }
            return predicate();
        };
        REQUIRE( waitUntil( [] { return GatedResource::s_started.load(); } ) );
        CHECK( pending.load() == 1u );
        const ResourceSnapshot initial = ResourceCache::Inspect( original );
        REQUIRE( initial._state == ResourceState::RES_LOADING );
        CHECK( initial._guid != I64_LOWEST );
        CHECK( ResourceCache::Inspect( INVALID_HANDLE<GatedResource> )._state == ResourceState::RES_UNKNOWN );
        const Handle<GatedResource> outOfBounds{ ._generation = 0u, ._index = 0xFFFFFEu };
        CHECK( ResourceCache::Inspect( outOfBounds )._state == ResourceState::RES_UNKNOWN );

        std::atomic_bool stop{ false };
        std::atomic_bool sawRemoved{ false };
        std::atomic_uint samples{ 0u };
        std::atomic_uint invalidSnapshots{ 0u };
        std::thread reader( [&]
        {
            while ( !stop.load() )
            {
                const ResourceSnapshot snapshot = ResourceCache::Inspect( original );
                if ( snapshot._state == ResourceState::RES_UNKNOWN )
                {
                    sawRemoved = true;
                    if ( snapshot._guid != I64_LOWEST )
                    {
                        ++invalidSnapshots;
                    }
                }
                else if ( snapshot._guid != initial._guid )
                {
                    ++invalidSnapshots;
                }
                ++samples;
            }
        } );
        SCOPE_EXIT
        {
            stop = true;
            reader.join();
        };
        REQUIRE( waitUntil( [&] { return samples.load() > 0u; } ) );
        GatedResource::s_release = true;
        REQUIRE( waitUntil( [&] { return pending.load() == 0u; } ) );
        CHECK_FALSE( GatedResource::s_timedOut.load() );
        if ( fail )
        {
            CHECK( ResourceCache::Inspect( original )._state == ResourceState::RES_UNKNOWN );
        }
        else
        {
            CHECK( ResourceCache::Inspect( original )._state == ResourceState::RES_LOADED );
            DestroyResource( handle, true );
        }
        REQUIRE( waitUntil( [&] { return sawRemoved.load(); } ) );
        CHECK( invalidSnapshots.load() == 0u );
    }

    TEST_CASE( "A cached resource can be waited for while its background load runs", "[resources][threading]" )
    {
        const bool fail = GENERATE( false, true );
        platformInitRunListener::PlatformInit();
        ResourceLoaderScope scope{};

        ResourceDescriptor<GatedResource> descriptor{ fail ? "wait-for-load-failure" : "wait-for-load-success" };
        descriptor.flag( fail );
        descriptor.waitForReady( false );
        std::atomic_uint pending{ 0u };
        Handle<GatedResource> background = CreateResource( descriptor, pending );
        SCOPE_EXIT
        {
            FinishLoad( background, pending );
        };

        descriptor.waitForReady( true );
        bool wasInCache = false;
        std::atomic_uint cachedPending{ 0u };
        Handle<GatedResource> cached = CreateResource( descriptor, wasInCache, cachedPending );
        CHECK( wasInCache );
        CHECK( cachedPending.load() == 0u );
        CHECK( IsLoading( ResourceCache::Inspect( cached )._state ) );

        GatedResource::s_release = true;
        const bool isLoaded = WaitForLoad( cached, scope._context.taskPool( TaskPoolType::ASSET_LOADER ) );
        CHECK( isLoaded != fail );
        CHECK_FALSE( GatedResource::s_timedOut.load() );
        DestroyResource( cached, true );
    }

    TEST_CASE( "A background resource load leaves Parallel_For partitions to other threads", "[resources][threading]" )
    {
        platformInitRunListener::PlatformInit();
        ResourceLoaderScope scope{};

        ResourceDescriptor<GatedResource> descriptor{ "load-helper-block" };
        descriptor.waitForReady( false );
        std::atomic_uint pending{ 0u };
        Handle<GatedResource> handle = CreateResource( descriptor, pending );
        SCOPE_EXIT
        {
            FinishLoad( handle, pending );
        };
        while ( !GatedResource::s_started.load() )
        {
            std::this_thread::yield();
        }

        // The pool's only worker runs the load, so a partition away from the main thread ran inside that load
        std::atomic_uint stolenPartitions{ 0u };
        ParallelForDescriptor partitions{};
        partitions._iterCount     = 2u;
        partitions._partitionSize = 1u;
        partitions._priority      = TaskPriority::HIGH;
        TaskPool& loader = scope._context.taskPool( TaskPoolType::ASSET_LOADER );
        Parallel_For( loader, partitions, [&stolenPartitions]( const U32 start, const U32 end )
        {
            if ( !Runtime::isMainThread() )
            {
                stolenPartitions.fetch_add( end - start );
                return;
            }
            // The load needs one whole attempt to take the other partition
            const U32 target = GatedResource::s_waits.load() + 2u;
            while ( GatedResource::s_waits.load() < target && !GatedResource::s_timedOut.load() )
            {
                std::this_thread::yield();
            }
        } );

        CHECK( stolenPartitions.load() == 0u );
        CHECK_FALSE( GatedResource::s_timedOut.load() );
    }
}
