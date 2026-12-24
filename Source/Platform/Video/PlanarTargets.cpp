// Copyright (c) 2026 DIVIDE-Studio

#include "Headers/PlanarTargets.h"

#include "Headers/GFXDevice.h"
#include "Headers/GFXRTPool.h"
#include "Core/Time/Headers/ApplicationTimer.h"
#include "Platform/Video/Textures/Headers/SamplerDescriptor.h"
#include "Platform/Video/Textures/Headers/TextureDescriptor.h"

namespace Divide
{
    namespace
    {
        [[nodiscard]] SamplerDescriptor EdgeClampedSampler( const TextureFilter filter, const TextureMipSampling mipSampling )
        {
            SamplerDescriptor sampler = {};
            sampler._wrapU       = TextureWrap::CLAMP_TO_EDGE;
            sampler._wrapV       = TextureWrap::CLAMP_TO_EDGE;
            sampler._wrapW       = TextureWrap::CLAMP_TO_EDGE;
            sampler._minFilter   = filter;
            sampler._magFilter   = filter;
            sampler._mipSampling = mipSampling;
            return sampler;
        }

        /// Reflections and refractions hold lit (HDR, linear) scene colour that gets composited back into the HDR scene, so use a
        /// float format to avoid clamping highlights to 1.0 and banding in dark areas.
        [[nodiscard]] TextureDescriptor SceneColourDescriptor( const MipMappingState mipMapping )
        {
            TextureDescriptor descriptor{};
            descriptor._dataType        = GFXDataFormat::FLOAT_16;
            descriptor._packing         = GFXImagePacking::UNNORMALIZED;
            descriptor._mipMappingState = mipMapping;
            return descriptor;
        }
    }

    PlanarTargets::PlanarTargets( GFXRTPool& pool, const TextureDescriptor& oitNormals )
        : _pool( pool )
        , _oitNormals( oitNormals )
    {
    }

    PlanarTargets::~PlanarTargets()
    {
        DIVIDE_UNUSED( update( {}, _resolution ) );
    }

    size_t PlanarTargets::SlotCount( const U32 surfaces, const size_t slotLimit ) noexcept
    {
        return std::min( static_cast<size_t>( surfaces ), slotLimit );
    }

    PlanarTargets::KindNames PlanarTargets::NamesOf( const Kind kind ) noexcept
    {
        if ( kind == Kind::REFLECTION )
        {
            using Names = RenderTargetNames::REFLECT;
            return { Names::PLANAR, Names::PLANAR_OIT, Names::UTILS, "Reflection" };
        }

        using Names = RenderTargetNames::REFRACT;
        return { Names::PLANAR, Names::PLANAR_OIT, Names::UTILS, "Refraction" };
    }

    bool PlanarTargets::update( const PlanarTargetDemand& demand, const vec2<U16> resolution )
    {
        const std::array<U32, to_base( Kind::COUNT )> surfaces{ demand._reflectors, demand._refractors };

        const bool resized = _resolution != resolution;
        _resolution = resolution;

        bool texturesReplaced = false;
        for ( U8 i = 0u; i < to_base( Kind::COUNT ); ++i )
        {
            const Kind kind       = static_cast<Kind>( i );
            const KindNames names = NamesOf( kind );
            const size_t wanted   = SlotCount( surfaces[i], names._planar.size() );
            size_t& held          = _heldSlots[i];
            if ( held == wanted && !(resized && held > 0u) )
            {
                continue;
            }

            PROFILE_SCOPE( "Update planar targets", Profiler::Category::Graphics );
            const D64 startUS = Time::App::ElapsedMicroseconds();

            texturesReplaced = texturesReplaced || held > wanted || (resized && held > 0u);

            // An OIT target wraps its slot's textures, so it goes first
            for ( ; held > wanted; --held )
            {
                release( names._oit[held - 1u] );
                release( names._planar[held - 1u] );
            }
            if ( held == 0u && wanted == 0u )
            {
                release( names._utils.BLUR );
                release( names._utils.HI_Z );
            }
            else if ( held > 0u && resized )
            {
                resize( names._utils.BLUR );
                resize( names._utils.HI_Z );
                for ( size_t slot = 0u; slot < held; ++slot )
                {
                    // The other way around: the OIT target picks up its slot's new textures
                    resize( names._planar[slot] );
                    resize( names._oit[slot] );
                }
            }

            if ( held == 0u && wanted > 0u )
            {
                allocateShared( kind );
            }
            for ( ; held < wanted; ++held )
            {
                allocateSlot( kind, held );
            }

            const D64 durationMS = Time::MicrosecondsToMilliseconds( Time::App::ElapsedMicroseconds() - startUS );
            Console::printfn( "{} planar targets: {} of {} slots at {}x{} ({:.2f} ms).", //format
                              names._label,                                              //kind
                              held,                                                      //slots held
                              names._planar.size(),                                      //slot limit
                              _resolution.width,                                         //width
                              _resolution.height,                                        //height
                              durationMS );                                              //duration
        }

        return texturesReplaced;
    }

    void PlanarTargets::allocateShared( const Kind kind )
    {
        const KindNames names = NamesOf( kind );

        TextureDescriptor hiZDescriptor{};
        hiZDescriptor._dataType        = GFXDataFormat::FLOAT_32;
        hiZDescriptor._baseFormat      = GFXImageFormat::RED;
        hiZDescriptor._packing         = GFXImagePacking::UNNORMALIZED;
        hiZDescriptor._mipMappingState = MipMappingState::MANUAL;
        AddImageUsageFlag( hiZDescriptor, ImageUsage::SHADER_WRITE );

        SamplerDescriptor hiZSampler = EdgeClampedSampler( TextureFilter::NEAREST, TextureMipSampling::NEAREST );
        hiZSampler._anisotropyLevel  = 0u;
        hiZSampler._lod._min         = 0.f;

        RenderTargetDescriptor descriptor = {};
        descriptor._resolution = _resolution;
        descriptor._attachments =
        {
            InternalRTAttachmentDescriptor{ hiZDescriptor, hiZSampler, RTAttachmentType::COLOUR, RTColourAttachmentSlot::SLOT_0 }
        };
        Util::StringFormatTo( descriptor._name, "HiZ_{}", names._label );
        names._utils.HI_Z = allocate( descriptor );

        descriptor._attachments =
        {
            InternalRTAttachmentDescriptor
            {
                SceneColourDescriptor( MipMappingState::OFF ),
                EdgeClampedSampler( TextureFilter::LINEAR, TextureMipSampling::NONE ),
                RTAttachmentType::COLOUR,
                RTColourAttachmentSlot::SLOT_0
            }
        };
        Util::StringFormatTo( descriptor._name, "{}_blur", names._label );
        names._utils.BLUR = allocate( descriptor );
    }

    void PlanarTargets::allocateSlot( const Kind kind, const size_t slot )
    {
        const KindNames names = NamesOf( kind );
        const SamplerDescriptor sceneSampler = EdgeClampedSampler( TextureFilter::LINEAR, TextureMipSampling::NONE );

        TextureDescriptor colourDescriptor = SceneColourDescriptor( MipMappingState::MANUAL );
        if ( kind == Kind::REFRACTION )
        {
            // Water writes its foam edge into the refraction colour's alpha channel from a compute pass
            AddImageUsageFlag( colourDescriptor, ImageUsage::SHADER_WRITE );
        }

        TextureDescriptor depthDescriptor{};
        depthDescriptor._dataType        = GFXDataFormat::UNSIGNED_INT;
        depthDescriptor._baseFormat      = GFXImageFormat::RED;
        depthDescriptor._packing         = GFXImagePacking::DEPTH;
        depthDescriptor._mipMappingState = MipMappingState::OFF;

        RenderTargetDescriptor descriptor = {};
        descriptor._resolution = _resolution;
        descriptor._attachments =
        {
            InternalRTAttachmentDescriptor{ colourDescriptor, sceneSampler, RTAttachmentType::COLOUR, RTColourAttachmentSlot::SLOT_0 },
            InternalRTAttachmentDescriptor{ depthDescriptor,  sceneSampler, RTAttachmentType::DEPTH,  RTColourAttachmentSlot::SLOT_0 }
        };
        Util::StringFormatTo( descriptor._name, "{}_Planar_{}", names._label, slot );
        names._planar[slot] = allocate( descriptor );

        RenderTarget* const target    = _pool.getRenderTarget( names._planar[slot] );
        RTAttachment* const colourAtt = target->getAttachment( RTAttachmentType::COLOUR );
        RTAttachment* const depthAtt  = target->getAttachment( RTAttachmentType::DEPTH );

        const SamplerDescriptor oitSampler = EdgeClampedSampler( TextureFilter::NEAREST, TextureMipSampling::NONE );

        descriptor._attachments =
        {
            InternalRTAttachmentDescriptor{ SceneColourDescriptor( MipMappingState::OFF ), oitSampler, RTAttachmentType::COLOUR, GFXDevice::ScreenTargets::ACCUMULATION, false },
            InternalRTAttachmentDescriptor{ _oitNormals,                                   oitSampler, RTAttachmentType::COLOUR, GFXDevice::ScreenTargets::NORMALS,      false }
        };
        descriptor._externalAttachments =
        {
            ExternalRTAttachmentDescriptor{ colourAtt, colourAtt->_descriptor._sampler, RTAttachmentType::COLOUR, GFXDevice::ScreenTargets::MODULATE },
            ExternalRTAttachmentDescriptor{ depthAtt,  depthAtt->_descriptor._sampler,  RTAttachmentType::DEPTH,  RTColourAttachmentSlot::SLOT_0 }
        };
        Util::StringFormatTo( descriptor._name, "OIT_{}_Planar_{}", names._label, slot );
        names._oit[slot] = allocate( descriptor );

        target->allowSkippedDraws( true );
        _pool.getRenderTarget( names._oit[slot] )->allowSkippedDraws( true );
    }

    RenderTargetID PlanarTargets::allocate( const RenderTargetDescriptor& descriptor )
    {
        return _pool.allocateRT( descriptor )._targetID;
    }

    void PlanarTargets::release( RenderTargetID& target )
    {
        if ( target == INVALID_RENDER_TARGET_ID )
        {
            return;
        }

        RenderTargetHandle handle{ _pool.getRenderTarget( target ), target };
        DIVIDE_EXPECTED_CALL( _pool.deallocateRT( handle ) );
        target = INVALID_RENDER_TARGET_ID;
    }

    void PlanarTargets::resize( const RenderTargetID target )
    {
        _pool.getRenderTarget( target )->resize( _resolution.width, _resolution.height );
    }

} //namespace Divide
