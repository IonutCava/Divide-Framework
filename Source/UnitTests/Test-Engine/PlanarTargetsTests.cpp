// Copyright (c) 2026 DIVIDE-Studio
#include "UnitTests/unitTestCommon.h"
#include "UnitTests/Test-Engine/GFXDeviceTestAccess.h"
#include "UnitTests/Test-Engine/KernelTestAccess.h"
#include "Core/Headers/Application.h"
#include "Core/Headers/Kernel.h"
#include "Core/Headers/PlatformContext.h"
#include "Core/Resources/Headers/ResourceCache.h"
#include "Platform/Video/Headers/GFXRTPool.h"
#include "Platform/Video/Headers/PlanarTargets.h"
#include "Platform/Video/Textures/Headers/Texture.h"

namespace Divide
{
    namespace
    {
        using Reflect = RenderTargetNames::REFLECT;
        using Refract = RenderTargetNames::REFRACT;

        [[nodiscard]] size_t LiveTargets( const GFXRTPool& pool )
        {
            return static_cast<size_t>( std::ranges::count_if( pool.getRenderTargets(), []( const RenderTarget_uptr& target )
            {
                return target != nullptr;
            } ) );
        }

        [[nodiscard]] size_t HeldSlots( const std::span<const RenderTargetID> targets )
        {
            return static_cast<size_t>( std::ranges::count_if( targets, []( const RenderTargetID target )
            {
                return target != INVALID_RENDER_TARGET_ID;
            } ) );
        }

        [[nodiscard]] Handle<Texture> ColourOf( const GFXRTPool& pool, const RenderTargetID target, const RTColourAttachmentSlot slot )
        {
            return pool.getRenderTarget( target )->getAttachment( RTAttachmentType::COLOUR, slot )->texture();
        }
    }

    TEST_CASE( "Planar targets exist only while a loaded surface can need them", "[renderer][reflection][render_target]" )
    {
        platformInitRunListener::PlatformInit();
        const platformInitRunListener::LocalizationScope localization{};

        Application app;
        Kernel kernel{ EngineCommandLine{}, app };
        PlatformContext& context = kernel.platformContext();
        SCOPE_EXIT
        {
            Attorney::KernelTestAccess::ReleaseUninitializedManagers( kernel );
            Attorney::GFXDeviceTestAccess::DestroyNoneAPIIfUninitialized( context.gfx() );
            context.terminate();
        };
        REQUIRE( Attorney::GFXDeviceTestAccess::CreateNoneAPI( context.gfx() ) == ErrorCode::NO_ERR );
        ResourceCache::Init( RenderAPI::None, context );
        SCOPE_EXIT
        {
            ResourceCache::Stop();
        };

        TextureDescriptor normals{};
        normals._dataType        = GFXDataFormat::FLOAT_16;
        normals._packing         = GFXImagePacking::UNNORMALIZED;
        normals._mipMappingState = MipMappingState::OFF;

        const vec2<U16> RESOLUTION{ 64u, 36u };
        // Per slot: the scene target and its OIT target. Per kind: blur and Hi-Z
        constexpr size_t PER_SLOT = 2u;
        constexpr size_t PER_KIND = 2u;

        GFXRTPool pool{ context.gfx() };
        PlanarTargets targets{ pool, normals };

        SECTION( "No surfaces, no targets" )
        {
            CHECK_FALSE( targets.update( {}, RESOLUTION ) );
            CHECK( LiveTargets( pool ) == 0u );
            CHECK( Reflect::PLANAR[0] == INVALID_RENDER_TARGET_ID );
            CHECK( Reflect::UTILS.HI_Z == INVALID_RENDER_TARGET_ID );
            CHECK( Refract::UTILS.BLUR == INVALID_RENDER_TARGET_ID );
        }

        SECTION( "Reflections and refractions are held apart and capped" )
        {
            CHECK_FALSE( targets.update( { ._reflectors = 1u }, RESOLUTION ) );
            CHECK( LiveTargets( pool ) == PER_KIND + PER_SLOT );
            CHECK( HeldSlots( Reflect::PLANAR ) == 1u );
            CHECK( HeldSlots( Reflect::PLANAR_OIT ) == 1u );
            CHECK( HeldSlots( Refract::PLANAR ) == 0u );
            CHECK( Refract::UTILS.HI_Z == INVALID_RENDER_TARGET_ID );

            CHECK_FALSE( targets.update( { ._reflectors = 100u, ._refractors = 1u }, RESOLUTION ) );
            CHECK( HeldSlots( Reflect::PLANAR ) == Reflect::PLANAR.size() );
            CHECK( HeldSlots( Refract::PLANAR ) == 1u );
            CHECK( LiveTargets( pool ) == 2u * PER_KIND + (Reflect::PLANAR.size() + 1u) * PER_SLOT );
        }

        SECTION( "Growing keeps the textures in use, shrinking reports stale ones and frees everything" )
        {
            DIVIDE_UNUSED( targets.update( { ._reflectors = 1u }, RESOLUTION ) );
            const Handle<Texture> first = ColourOf( pool, Reflect::PLANAR[0], RTColourAttachmentSlot::SLOT_0 );

            CHECK_FALSE( targets.update( { ._reflectors = 2u }, RESOLUTION ) );
            CHECK( ColourOf( pool, Reflect::PLANAR[0], RTColourAttachmentSlot::SLOT_0 ) == first );

            CHECK( targets.update( { ._reflectors = 1u }, RESOLUTION ) );
            CHECK( ColourOf( pool, Reflect::PLANAR[0], RTColourAttachmentSlot::SLOT_0 ) == first );
            CHECK( Reflect::PLANAR[1] == INVALID_RENDER_TARGET_ID );

            CHECK( targets.update( {}, RESOLUTION ) );
            CHECK( LiveTargets( pool ) == 0u );

            // A later scene takes the freed places instead of growing the pool
            const size_t poolSize = pool.getRenderTargets().size();
            CHECK_FALSE( targets.update( { ._reflectors = 1u }, RESOLUTION ) );
            CHECK( pool.getRenderTargets().size() == poolSize );
        }

        SECTION( "A new resolution resizes the held slots only and keeps OIT on its slot's texture" )
        {
            // Nothing is held yet, so nothing goes stale
            CHECK_FALSE( targets.update( {}, vec2<U16>{ 32u, 18u } ) );

            DIVIDE_UNUSED( targets.update( { ._reflectors = 1u, ._refractors = 1u }, RESOLUTION ) );
            const vec2<U16> LARGER{ 128u, 72u };
            CHECK( targets.update( { ._reflectors = 2u, ._refractors = 1u }, LARGER ) );
            CHECK( HeldSlots( Reflect::PLANAR ) == 2u );
            for ( const RenderTarget_uptr& target : pool.getRenderTargets() )
            {
                CHECK( target->getResolution() == LARGER );
            }
            CHECK( ColourOf( pool, Reflect::PLANAR_OIT[0], GFXDevice::ScreenTargets::MODULATE ) ==
                   ColourOf( pool, Reflect::PLANAR[0], RTColourAttachmentSlot::SLOT_0 ) );
        }
    }
}
