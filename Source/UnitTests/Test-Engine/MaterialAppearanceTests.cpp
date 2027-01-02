// Copyright (c) 2026 DIVIDE-Studio

#include "UnitTests/unitTestCommon.h"
#include "UnitTests/Test-Engine/KernelTestAccess.h"
#include "UnitTests/Test-Platform/TemporaryDirectory.h"

#include "Core/Headers/Application.h"
#include "Core/Headers/Kernel.h"
#include "Core/Headers/PlatformContext.h"
#include "Core/Resources/Headers/ResourceCache.h"
#include "Geometry/Material/Headers/MaterialAppearance.h"
#include "Managers/Headers/ProjectManager.h"
#include "Managers/Headers/RenderPassManager.h"
#include "Platform/File/Headers/FileManagement.h"
#include "Utility/Headers/XMLNode.h"

namespace Divide
{
    namespace
    {
        [[nodiscard]] XML::Document SavedMaterial( const Material& material )
        {
            XML::Document document;
            material.saveToXML( document.root().appendChild( "Material" ) );
            return document;
        }

        [[nodiscard]] string ElementText( const XML::Document& material, const std::string_view name )
        {
            XML::Document document;
            document.root().appendCopy( material.root().child( "Material" ).child( name ) );
            return document.toString( XML::Indent::FOUR_SPACES );
        }

        void ChangeEverySetting( Material::Properties& properties )
        {
            properties.shadingMode( ShadingMode::PBR_SG );
            properties.baseColour( FColour4{ 0.1f, 0.2f, 0.3f, 0.4f } );
            properties.emissive( FColour3{ 0.5f, 0.6f, 0.7f } );
            properties.ambient( FColour3{ 0.15f, 0.25f, 0.35f } );
            properties.specular( FColour3{ 0.45f, 0.55f, 0.65f } );
            properties.specGloss( Material::SpecularGlossiness{ 0.75f, 0.85f } );
            properties.dielectricSpecular( { ._colour = FColour3{ 0.9f, 0.8f, 0.7f }, ._factor = 0.5f, ._ior = 1.3f } );
            properties.metallic( 0.95f );
            properties.roughness( 0.05f );
            properties.occlusion( 0.12f );
            properties.occlusionStrength( 0.13f );
            properties.normalScale( 0.14f );
            properties.bumpMethod( BumpMethod::PARALLAX );
            properties.parallaxFactor( 0.16f );
            properties.parallaxSelfShadow( true );
            properties.parallaxDepthOffset( true );
            properties.parallaxClipUV( true );
            properties.parallaxCurvature( true );
            properties.transmission( 0.17f );
            properties.toggleTransparency( false );
            properties.useAlphaDiscard( false );
            properties.alphaTested( true );
            properties.alphaCutoff( 0.18f );
            properties.ignoreTexDiffuseAlpha( true );
            properties.albedoAlphaIsOpacity( true );
            properties.doubleSided( true );
            properties.receivesShadows( false );
            properties.decalLayerMask( 5u );
            properties.specularAntiAliasing( true );
            properties.reflectorType( ReflectorType::PLANAR );
            properties.roughReflections( true );
            properties.refractorType( RefractorType::PLANAR );
        }
    }

    TEST_CASE( "The look of a material holds every saved setting that isn't tied to its mesh", "[materials][material_appearance]" )
    {
        Material source{ ResourceDescriptor<Material>{ "appearance-source" } };
        Material target{ ResourceDescriptor<Material>{ "appearance-target" } };
        ChangeEverySetting( source.properties() );

        const MaterialAppearance look{ source };
        CHECK( look.changedSettings( source ) == 0u );
        for ( U8 i = 0u; i < to_base( MaterialSetting::COUNT ); ++i )
        {
            CAPTURE( i );
            CHECK( ( look.changedSettings( target ) & MaterialSettingBit( static_cast<MaterialSetting>( i ) ) ) != 0u );
        }

        // A new saved setting has to be added to MaterialAppearance and to ChangeEverySetting, or to this list
        constexpr std::array<std::string_view, 3u> NOT_CHANGED{ "version", "skinningMode", "alphaModeFromContent" };
        const XML::Document savedSource = SavedMaterial( source );
        const XML::Document savedTarget = SavedMaterial( target );
        for ( const XML::Node element : savedSource.root().child( "Material" ).children() )
        {
            INFO( "saved setting: " << element.name() );
            const bool changed = ElementText( savedSource, element.name() ) != ElementText( savedTarget, element.name() );
            CHECK( changed == ( std::ranges::find( NOT_CHANGED, element.name() ) == NOT_CHANGED.end() ) );
        }

        look.applyTo( target );
        CHECK( look.changedSettings( target ) == 0u );
        CHECK( SavedMaterial( target ).toString( XML::Indent::FOUR_SPACES ) == savedSource.toString( XML::Indent::FOUR_SPACES ) );

        Material reloaded{ ResourceDescriptor<Material>{ "appearance-reloaded" } };
        reloaded.loadFromXML( savedSource.root().child( "Material" ) );
        CHECK( look.changedSettings( reloaded ) == 0u );
    }

    TEST_CASE( "Settings that a material works out itself are worked out again after a look is applied", "[materials][material_appearance]" )
    {
        Material source{ ResourceDescriptor<Material>{ "derived-source" } };
        Material target{ ResourceDescriptor<Material>{ "derived-target" } };
        source.properties().alphaModeFromContent( true );
        target.properties().alphaTested( true );
        target.properties().decalLayerMask( 5u );

        const MaterialAppearance look{ source };
        CHECK( look.changedSettings( target ) == ( MaterialSettingBit( MaterialSetting::ALPHA_TEST ) | MaterialSettingBit( MaterialSetting::DECAL_LAYERS ) ) );
        look.applyTo( target );
        CHECK( target.properties().overrides().alphaModeFromContent() );
        CHECK_FALSE( target.properties().decalLayerMaskAuthored() );

        auto ret = target.update( 0u );
        DIVIDE_UNUSED( ret );
        CHECK_FALSE( target.properties().overrides().alphaTested() );
        CHECK( look.changedSettings( target ) == 0u );
    }

    TEST_CASE( "Only the chosen settings of a look are applied", "[materials][material_appearance]" )
    {
        Material source{ ResourceDescriptor<Material>{ "chosen-source" } };
        Material target{ ResourceDescriptor<Material>{ "chosen-target" } };
        source.properties().roughness( 0.25f );
        source.properties().metallic( 0.75f );
        source.properties().doubleSided( true );

        const MaterialAppearance look{ source };
        look.applyTo( target, MaterialSettingBit( MaterialSetting::ROUGHNESS ) );
        CHECK( target.properties().roughness() == Catch::Approx( 0.25f ) );
        CHECK( target.properties().metallic() == Catch::Approx( 0.f ) );
        CHECK_FALSE( target.properties().doubleSided() );
    }

    TEST_CASE( "The look of a material tells even the smallest edit of a colour", "[materials][material_appearance]" )
    {
        Material material{ ResourceDescriptor<Material>{ "appearance-small-edit" } };
        const MaterialAppearance look{ material };
        material.properties().ambient( FColour3{ 1e-8f, 0.f, 0.f } );
        CHECK( look.changedSettings( material ) == MaterialSettingBit( MaterialSetting::AMBIENT ) );

        look.applyTo( material );
        CHECK( material.properties().ambient().r == 0.f );

        material.properties().dielectricSpecular( { ._colour = FColour3{ 0.9999999f, 1.f, 1.f } } );
        CHECK( look.changedSettings( material ) == MaterialSettingBit( MaterialSetting::SPECULAR_TINT ) );
        look.applyTo( material );
        CHECK( look.changedSettings( material ) == 0u );
    }

    TEST_CASE( "A change that needs no new shader stays pending until the material's next update", "[materials]" )
    {
        Material material{ ResourceDescriptor<Material>{ "pending-update" } };
        material.properties().dielectricSpecular( { ._ior = 1.3f } );
        auto ret = material.update( 0u );
        ret = material.update( 0u );
        REQUIRE_FALSE( material.updatePending() );

        material.properties().dielectricSpecular( { ._ior = 1.4f } );
        CHECK( material.updatePending() );
        ret = material.update( 0u );
        CHECK_FALSE( material.updatePending() );

        // Gives the material's block in the shared buffer back
        material.properties().dielectricSpecular( {} );
        ret = material.update( 0u );
        DIVIDE_UNUSED( ret );
    }

    TEST_CASE( "Applying a look that a material already has changes nothing", "[materials][material_appearance]" )
    {
        Material source{ ResourceDescriptor<Material>{ "equal-source" } };
        Material target{ ResourceDescriptor<Material>{ "equal-target" } };
        ChangeEverySetting( source.properties() );

        const MaterialAppearance look{ source };
        look.applyTo( target );
        auto ret = target.update( 0u );
        DIVIDE_UNUSED( ret );
        const U64 revision = target.coverageRevision();
        look.applyTo( target );
        CHECK( target.update( 0u ) == to_base( MaterialUpdateResult::OK ) );
        CHECK( target.coverageRevision() == revision );
    }

    TEST_CASE( "A look only fits a material that uses its textures in the same way", "[materials][material_appearance]" )
    {
        const auto ownShaders = []( Material*, const RenderStagePass& ) { return ShaderProgramDescriptor{}; };
        const Material standard{ ResourceDescriptor<Material>{ "appearance-standard" } };
        const Material otherStandard{ ResourceDescriptor<Material>{ "appearance-other-standard" } };
        Material special{ ResourceDescriptor<Material>{ "appearance-special" } };
        special.computeShaderCBK( ownShaders );
        Material otherSpecial{ ResourceDescriptor<Material>{ "appearance-other-special" } };
        otherSpecial.computeShaderCBK( ownShaders );
        Material::ShaderData treeShaders{};
        treeShaders._colourShaderVertSource = "tree";
        Material tree{ ResourceDescriptor<Material>{ "appearance-tree" } };
        tree.baseShaderData( treeShaders );

        CHECK( MaterialAppearance{ standard }.fits( otherStandard ) );
        CHECK_FALSE( MaterialAppearance{ standard }.fits( special ) );
        CHECK_FALSE( MaterialAppearance{ special }.fits( standard ) );
        CHECK_FALSE( MaterialAppearance{ special }.fits( otherSpecial ) );
        CHECK_FALSE( MaterialAppearance{ standard }.fits( tree ) );
        CHECK_FALSE( MaterialAppearance{ tree }.fits( standard ) );
    }

    TEST_CASE( "A look keeps its images loaded and brings them back", "[materials][material_appearance][resources]" )
    {
        platformInitRunListener::PlatformInit();
        const platformInitRunListener::LocalizationScope localization{};
        const TemporaryDirectory folder{ "divide-material-look" };
        REQUIRE( createDirectory( folder._path / "Editor" ) == FileError::NONE );
        const ResourcePath previousXML = Paths::g_xmlDataLocation;
        Paths::g_xmlDataLocation = folder._path;
        SCOPE_EXIT { Paths::g_xmlDataLocation = previousXML; };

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

        WriteBinary( folder._path, "image.pgm", "P5\n2 2\n255\nABCD" );
        ResourceDescriptor<Texture> descriptor{ "look-image" };
        descriptor.assetLocation( folder._path );
        descriptor.assetName( "image.pgm" );
        descriptor.waitForReady( true );

        constexpr TextureSlot SLOT = TextureSlot::ROUGHNESS;
        const SamplerDescriptor sampler{ ._wrapU = TextureWrap::CLAMP_TO_EDGE };
        const UVTransform mapping{ ._offset = { 0.25f, 0.5f } };
        auto source = std::make_unique<Material>( ResourceDescriptor<Material>{ "look-source" } );
        Material target{ ResourceDescriptor<Material>{ "look-target" } };
        const MaterialAppearance withoutImage{ *source };
        REQUIRE( source->setTexture( SLOT, descriptor, sampler, TextureOperation::REPLACE, true ) );
        source->setTextureUVMapping( SLOT, 1u, mapping );
        const Handle<Texture> image = source->getTexture( SLOT );
        auto withImage = std::make_unique<const MaterialAppearance>( *source );
        CHECK( withImage->changedSettings( target ) == MaterialSettingBit( SLOT ) );

        // Only the look still holds the image after this
        withoutImage.applyTo( *source );
        CHECK( withoutImage.changedSettings( *source ) == 0u );
        CHECK( source->getTexture( SLOT ) == INVALID_HANDLE<Texture> );
        CHECK( source->getTextureInfo( SLOT )._uvSet == 0u );
        CHECK( source->getTextureInfo( SLOT )._uvTransform == UVTransform{} );
        source.reset();
        ResourceCache::OnFrameStart();
        REQUIRE( ResourceCache::Inspect( image )._state == ResourceState::RES_LOADED );

        withImage->applyTo( target );
        CHECK( withImage->changedSettings( target ) == 0u );
        const Material::TextureInfo& info = target.getTextureInfo( SLOT );
        CHECK( info._ptr == image );
        CHECK( info._sampler == sampler );
        CHECK( info._operation == TextureOperation::REPLACE );
        CHECK( info._useInGeometryPasses );
        CHECK( info._uvSet == 1u );
        CHECK( info._uvTransform == mapping );

        auto ret = target.update( 0u );
        DIVIDE_UNUSED( ret );
        const U64 revision = target.coverageRevision();
        withImage->applyTo( target );
        CHECK( target.coverageRevision() == revision );

        const auto changesAfter = [&target, &withImage]( const auto& change )
        {
            change();
            const U64 changes = withImage->changedSettings( target );
            withImage->applyTo( target );
            return changes;
        };
        CHECK( changesAfter( [&target] { target.setSampler( SLOT, {} ); } ) == MaterialSettingBit( SLOT ) );
        CHECK( changesAfter( [&target] { target.setTextureOperation( SLOT, TextureOperation::ADD ); } ) == MaterialSettingBit( SLOT ) );
        CHECK( changesAfter( [&target] { target.setTextureUVMapping( SLOT, 0u, {} ); } ) == MaterialSettingBit( SLOT ) );
        CHECK( withImage->changedSettings( target ) == 0u );

        withImage.reset();
        REQUIRE( target.setTexture( SLOT, INVALID_HANDLE<Texture>, {}, TextureOperation::NONE ) );
        ResourceCache::OnFrameStart();
        CHECK( ResourceCache::Inspect( image )._state == ResourceState::RES_UNKNOWN );
    }

    TEST_CASE( "Image slots come back from a scene file as they were saved", "[materials][resources][xml]" )
    {
        platformInitRunListener::PlatformInit();
        const platformInitRunListener::LocalizationScope localization{};
        const TemporaryDirectory folder{ "divide-material-images" };
        REQUIRE( createDirectory( folder._path / "Editor" ) == FileError::NONE );
        const ResourcePath previousXML = Paths::g_xmlDataLocation;
        Paths::g_xmlDataLocation = folder._path;
        SCOPE_EXIT { Paths::g_xmlDataLocation = previousXML; };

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

        constexpr TextureSlot SLOT = TextureSlot::NORMALMAP;
        WriteBinary( folder._path, "image.pgm", "P5\n2 2\n255\nABCD" );
        const auto newMaterial = [&folder]( const char* name, const bool withImage )
        {
            auto material = std::make_unique<Material>( ResourceDescriptor<Material>{ name } );
            if ( withImage )
            {
                ResourceDescriptor<Texture> descriptor{ "image.pgm", material->textureDescriptor( SLOT, false ) };
                descriptor.assetLocation( folder._path );
                descriptor.assetName( "image.pgm" );
                REQUIRE( material->setTexture( SLOT, descriptor, {}, TextureOperation::MULTIPLY ) );
            }
            return material;
        };
        const auto withImage = newMaterial( "images-with", true );
        const auto emptied = newMaterial( "images-emptied", true );
        const auto neverSet = newMaterial( "images-never-set", false );
        REQUIRE( emptied->overrideTexture( SLOT, INVALID_HANDLE<Texture>, {}, TextureOperation::NONE ) );
        const XML::Document savedWithImage = SavedMaterial( *withImage );
        const XML::Document savedEmptied = SavedMaterial( *emptied );
        const XML::Document savedNeverSet = SavedMaterial( *neverSet );
        const Handle<Texture> image = withImage->getTexture( SLOT );
        CHECK_FALSE( savedWithImage.toString( XML::Indent::TAB ).contains( '\\' ) );

        // The model or the scene's code sets the image again before the file is read
        const auto reloaded = newMaterial( "images-reloaded", true );
        reloaded->loadFromXML( savedNeverSet.root().child( "Material" ) );
        CHECK( reloaded->getTexture( SLOT ) == image );
        reloaded->loadFromXML( savedEmptied.root().child( "Material" ) );
        CHECK( reloaded->getTexture( SLOT ) == INVALID_HANDLE<Texture> );
        CHECK( SavedMaterial( *reloaded ).toString( XML::Indent::TAB ) == savedEmptied.toString( XML::Indent::TAB ) );
        neverSet->loadFromXML( savedEmptied.root().child( "Material" ) );
        CHECK( SavedMaterial( *neverSet ).toString( XML::Indent::TAB ) == savedEmptied.toString( XML::Indent::TAB ) );

        // The file asks for the texture that the material had, with the same settings
        reloaded->loadFromXML( savedWithImage.root().child( "Material" ) );
        CHECK( reloaded->getTexture( SLOT ) == image );

        // Another alpha cutoff needs other mips
        const auto cutout = newMaterial( "images-cutout", false );
        cutout->properties().alphaCutoff( 0.25f );
        ResourceDescriptor<Texture> albedo{ "image.pgm", cutout->textureDescriptor( TextureSlot::UNIT0, true ) };
        albedo.assetLocation( folder._path );
        albedo.assetName( "image.pgm" );
        REQUIRE( cutout->setTexture( TextureSlot::UNIT0, albedo, {}, TextureOperation::MULTIPLY ) );
        const XML::Document savedCutout = SavedMaterial( *cutout );
        const Handle<Texture> cutoutImage = cutout->getTexture( TextureSlot::UNIT0 );
        cutout->properties().alphaCutoff( 0.75f );
        const XML::Document savedOtherCutoff = SavedMaterial( *cutout );
        cutout->loadFromXML( savedCutout.root().child( "Material" ) );
        CHECK( cutout->getTexture( TextureSlot::UNIT0 ) == cutoutImage );
        cutout->loadFromXML( savedOtherCutoff.root().child( "Material" ) );
        CHECK( Get( cutout->getTexture( TextureSlot::UNIT0 ) )->descriptor()._textureOptions._alphaCutoff == 0.75f );

        // An older file doesn't know an image that the model or the scene's code sets
        reloaded->restoreFromXML( savedNeverSet.root().child( "Material" ) );
        CHECK( reloaded->getTexture( SLOT ) == image );

        // Restoring takes away an image that was only chosen since
        const auto chosen = newMaterial( "images-chosen", false );
        MaterialAppearance{ *withImage }.applyTo( *chosen );
        REQUIRE( chosen->getTexture( SLOT ) == image );
        chosen->restoreFromXML( savedNeverSet.root().child( "Material" ) );
        CHECK( SavedMaterial( *chosen ).toString( XML::Indent::TAB ) == savedNeverSet.toString( XML::Indent::TAB ) );

        // A look without the image also empties the slot for good, and undoing the first image leaves no trace
        const auto pasted = newMaterial( "images-pasted", true );
        const auto undone = newMaterial( "images-undone", false );
        const MaterialAppearance bare{ *undone };
        bare.applyTo( *pasted );
        CHECK( SavedMaterial( *pasted ).toString( XML::Indent::TAB ) == savedEmptied.toString( XML::Indent::TAB ) );
        MaterialAppearance{ *withImage }.applyTo( *undone );
        REQUIRE( undone->getTexture( SLOT ) == image );
        bare.applyTo( *undone );
        CHECK( SavedMaterial( *undone ).toString( XML::Indent::TAB ) == savedNeverSet.toString( XML::Indent::TAB ) );

        // The same image with another colour space or use is not what the material already has
        const auto edited = newMaterial( "images-edited", true );
        ResourceDescriptor<Texture> colourImage{ "image.pgm", edited->textureDescriptor( SLOT, true ) };
        colourImage.assetLocation( folder._path );
        colourImage.assetName( "image.pgm" );
        REQUIRE( edited->overrideTexture( SLOT, CreateResource( colourImage ), {}, TextureOperation::MULTIPLY, true ) );
        const XML::Document savedEdited = SavedMaterial( *edited );
        const auto fromModel = newMaterial( "images-from-model", true );
        fromModel->loadFromXML( savedEdited.root().child( "Material" ) );
        CHECK( fromModel->getTexture( SLOT ) == edited->getTexture( SLOT ) );
        CHECK( fromModel->getTextureInfo( SLOT )._useInGeometryPasses );
    }

    TEST_CASE( "An unreadable image is marked as a placeholder, and a slot counts its textures", "[materials][resources]" )
    {
        platformInitRunListener::PlatformInit();
        const platformInitRunListener::LocalizationScope localization{};
        const TemporaryDirectory folder{ "divide-material-placeholder" };
        const ResourcePath previousTextures = Paths::g_texturesLocation;
        Paths::g_texturesLocation = folder._path;
        SCOPE_EXIT { Paths::g_texturesLocation = previousTextures; };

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

        constexpr TextureSlot SLOT = TextureSlot::NORMALMAP;
        constexpr const char* PIXELS = "P5\n2 2\n255\nABCD";
        WriteBinary( folder._path, "image.pgm", PIXELS );
        WriteBinary( folder._path, "broken.pgm", "P5\n2 2" );
        WriteBinary( folder._path, Texture::MissingTextureFileName().c_str(), PIXELS );
        Material material{ ResourceDescriptor<Material>{ "placeholder-test" } };
        const auto load = [&folder, &material]( const char* name )
        {
            ResourceDescriptor<Texture> descriptor{ name, material.textureDescriptor( SLOT, false ) };
            descriptor.assetLocation( folder._path );
            descriptor.assetName( name );
            return CreateResource( descriptor );
        };

        Handle<Texture> broken = load( "broken.pgm" );
        const Handle<Texture> image = load( "image.pgm" );
        REQUIRE( broken != INVALID_HANDLE<Texture> );
        REQUIRE( image != INVALID_HANDLE<Texture> );
        CHECK( Get( broken )->isPlaceholder() );
        CHECK_FALSE( Get( image )->isPlaceholder() );
        DestroyResource( broken );

        // The slot tells that it held something else in between, also when the same texture returns
        REQUIRE( material.setTexture( SLOT, image, {}, TextureOperation::MULTIPLY ) );
        const MaterialAppearance look{ material };
        const U32 revision = material.getTextureInfo( SLOT )._revision;
        look.applyTo( material );
        CHECK( material.getTextureInfo( SLOT )._revision == revision );
        REQUIRE( material.overrideTexture( SLOT, INVALID_HANDLE<Texture>, {}, TextureOperation::NONE ) );
        look.applyTo( material );
        CHECK( material.getTexture( SLOT ) == image );
        CHECK( material.getTextureInfo( SLOT )._revision != revision );
    }
} //namespace Divide
