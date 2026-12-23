// Copyright (c) 2026 DIVIDE-Studio

#include "Headers/RenderTarget.h"

#include "Core/Headers/Kernel.h"
#include "Core/Headers/DisplayManager.h"
#include "Core/Resources/Headers/ResourceCache.h"

#include "Platform/Video/Headers/GFXDevice.h"
#include "Platform/Video/Textures/Headers/Texture.h"

#include "Utility/Headers/Localization.h"

namespace Divide {
namespace {
    const char* getAttachmentName(const RTAttachmentType type) noexcept 
    {
        switch (type)
        {
            case RTAttachmentType::COLOUR:         return "Colour";
            case RTAttachmentType::DEPTH:          return "Depth";
            case RTAttachmentType::DEPTH_STENCIL:  return "Depth_Stencil";
            default: break;
        };

        return "ERROR";
    };
};

RenderTarget::RenderTarget(GFXDevice& context, const RenderTargetDescriptor& descriptor)
    : GraphicsResource(context, Type::RENDER_TARGET, getGUID(), _ID(descriptor._name.c_str())),
     _descriptor(descriptor)
{
    if ( _descriptor._name.empty() )
    {
        Util::StringFormatTo( _descriptor._name, "DVD_FB_{}", getGUID() );
    }
}

bool RenderTarget::autoResolveAttachment( RTAttachment* att ) const
{
    if (att == nullptr || _descriptor._msaaSamples == 0u )
    {
        return false;
    }

    return att->_descriptor._autoResolve;
}

bool RenderTarget::create()
{
    std::ranges::fill(_attachmentsUsed, false);
    std::ranges::fill(_attachmentsAutoResolve, false);

    // Avoid invalid dimensions
    DIVIDE_ASSERT(getWidth() != 0 && getHeight() != 0, "glFramebuffer error: Invalid frame buffer dimensions!");

    const auto updateAttachment = [&](const RTAttachmentDescriptor& attDesc)
    {
        U8 attachmentIdx = to_U8( RT_DEPTH_ATTACHMENT_IDX );
        switch (attDesc._type)
        {
            case RTAttachmentType::DEPTH:
            case RTAttachmentType::DEPTH_STENCIL:
            {
                DIVIDE_ASSERT(attDesc._slot == RTColourAttachmentSlot::SLOT_0 );
                attachmentIdx = to_U8( RT_DEPTH_ATTACHMENT_IDX );
            } break;
            case RTAttachmentType::COLOUR:
            {
                attachmentIdx = to_base(attDesc._slot);
            } break;
            default:
                DIVIDE_UNEXPECTED_CALL();
        };

        RTAttachment_uptr& slotPtr = _attachments[attachmentIdx];
        if (slotPtr != nullptr)
        {
            // Reuse the RTAttachment object in-place so external attachment references (e.g. OIT -> SCREEN) stay valid across resize and MSAA switches.
            slotPtr->reset(attDesc);
        }
        else
        {
            slotPtr = std::make_unique<RTAttachment>(*this, attDesc);
        }

        return slotPtr.get();
    };

    for (const InternalRTAttachmentDescriptor& attDesc : _descriptor._attachments)
    {
        RTAttachment* att = updateAttachment(attDesc);

        const string texName = Util::StringFormat("RT_{}_Att_{}_{}_{}",
                                                  name().c_str(),
                                                  getAttachmentName(attDesc._type),
                                                  to_base(attDesc._slot),
                                                  getGUID());
        const bool needsMSAAResolve = autoResolveAttachment(att);

        Handle<Texture> renderTexture = INVALID_HANDLE<Texture>;
        Handle<Texture> resolveTexture = INVALID_HANDLE<Texture>;

        const TextureDescriptor renderTexDesc = BuildRenderTextureDescriptor( attDesc, _descriptor._msaaSamples );

        ResourceDescriptor<Texture> textureAttachment(texName + "_RENDER", renderTexDesc );
        textureAttachment.waitForReady(true);

        renderTexture = CreateResource(textureAttachment);

        const ImageUsage loadUsage = Get(renderTexture)->createWithData({}, vec3<U16>(getWidth(), getHeight(), 1u), {});
        if ( loadUsage == ImageUsage::SHADER_READ )
        {
            att->_renderUsage._usage = RTUsageTracker::Layout::SHADER_READ;
        }
        else if ( loadUsage == ImageUsage::RT_COLOUR_ATTACHMENT ||
                  loadUsage == ImageUsage::RT_DEPTH_ATTACHMENT ||
                  loadUsage == ImageUsage::RT_DEPTH_STENCIL_ATTACHMENT)
        {
            att->_renderUsage._usage = RTUsageTracker::Layout::ATTACHMENT;
        }
        else
        {
            DIVIDE_UNEXPECTED_CALL();
        }

        if ( needsMSAAResolve )
        {
            const TextureDescriptor resolveTexDesc = BuildResolveTextureDescriptor( attDesc );

            ResourceDescriptor<Texture> resolveTextureAttachment( texName + "_RESOLVE", resolveTexDesc );
            resolveTextureAttachment.waitForReady( true );

            resolveTexture = CreateResource( resolveTextureAttachment );

            const ImageUsage resolveLoadUsage = Get(resolveTexture)->createWithData( {}, vec3<U16>( getWidth(), getHeight(), 1u ), {} );
            if (resolveLoadUsage == ImageUsage::SHADER_READ)
            {
                att->_resolveUsage._usage = RTUsageTracker::Layout::SHADER_READ;
            }
            else if (resolveLoadUsage == ImageUsage::RT_RESOLVE_TARGET)
            {
                att->_resolveUsage._usage = RTUsageTracker::Layout::ATTACHMENT;
            }
            else
            {
                DIVIDE_UNEXPECTED_CALL();
            }
        }
        else
        {
            resolveTexture = GetResourceRef(renderTexture);
            att->_resolveUsage._usage = RTUsageTracker::Layout::COUNT;
        }

        att->setTexture(renderTexture, resolveTexture);
        DIVIDE_EXPECTED_CALL( initAttachment( att, attDesc._type, attDesc._slot ) );
    }

    for ( const ExternalRTAttachmentDescriptor& attDesc : _descriptor._externalAttachments )
    {
        Handle<Texture> renderTexture  = GetResourceRef(attDesc._externalAttachment->renderTexture());
        Handle<Texture> resolveTexture = GetResourceRef(attDesc._externalAttachment->resolvedTexture());

        DIVIDE_ASSERT(Get( renderTexture )->descriptor()._msaaSamples == _descriptor._msaaSamples);

        RTAttachment* att = updateAttachment(attDesc);
        att->setTexture( renderTexture, resolveTexture );
        DIVIDE_EXPECTED_CALL( initAttachment( att, attDesc._type, attDesc._slot ) );
    }

    return true;
}

bool RenderTarget::hasAttachment(const RTAttachmentType type, const RTColourAttachmentSlot slot) const
{
    return getAttachment(type, slot) != nullptr;
}

bool RenderTarget::usesAttachment(const RTAttachmentType type, const RTColourAttachmentSlot slot ) const
{
    return _attachmentsUsed[type == RTAttachmentType::COLOUR ? to_base(slot) : RT_DEPTH_ATTACHMENT_IDX];
}

RTAttachment* RenderTarget::getAttachment(const RTAttachmentType type, const RTColourAttachmentSlot slot ) const
{
    switch (type)
    {
        case RTAttachmentType::DEPTH:
        case RTAttachmentType::DEPTH_STENCIL:  DIVIDE_ASSERT(slot == RTColourAttachmentSlot::SLOT_0); return _attachments[RT_DEPTH_ATTACHMENT_IDX].get();
        case RTAttachmentType::COLOUR:         return _attachments[to_base(slot)].get();

        default:
        case RTAttachmentType::COUNT: break;
    }

    DIVIDE_UNEXPECTED_CALL();
}

U8 RenderTarget::getAttachmentCount(const RTAttachmentType type) const noexcept
{
    switch (type)
    {
        case RTAttachmentType::DEPTH:
        case RTAttachmentType::DEPTH_STENCIL: return _attachments[RT_DEPTH_ATTACHMENT_IDX] == nullptr ? 0u : 1;
        case RTAttachmentType::COLOUR:
        {
            U8 count = 0u;
            for (const auto& rt : _attachments)
            {
                if (rt != nullptr)
                {
                    ++count;
                }
            }

            return count;
        }
        default:
        case RTAttachmentType::COUNT: break;
    }

    DIVIDE_UNEXPECTED_CALL();
}

U16 RenderTarget::getWidth() const noexcept
{
    return getResolution().width;
}

U16 RenderTarget::getHeight() const noexcept
{
    return getResolution().height;
}

vec2<U16> RenderTarget::getResolution() const noexcept
{
    return _descriptor._resolution;
}

const Str<64>& RenderTarget::name() const noexcept
{
    return _descriptor._name;
}

TextureDescriptor RenderTarget::BuildRenderTextureDescriptor( const InternalRTAttachmentDescriptor& attDesc, const U8 msaaSamples ) noexcept
{
    TextureDescriptor desc = attDesc._texDescriptor;
    AddImageUsageFlag( desc, attDesc._type == RTAttachmentType::COLOUR
                                 ? ImageUsage::RT_COLOUR_ATTACHMENT
                                 : attDesc._type == RTAttachmentType::DEPTH_STENCIL
                                     ? ImageUsage::RT_DEPTH_STENCIL_ATTACHMENT
                                     : ImageUsage::RT_DEPTH_ATTACHMENT );
    desc._msaaSamples = msaaSamples;
    if ( msaaSamples > 0u )
    {
        RemoveImageUsageFlag( desc, ImageUsage::SHADER_READ );
        desc._mipMappingState = MipMappingState::OFF;
    }
    RemoveImageUsageFlag( desc, ImageUsage::RT_RESOLVE_TARGET );
    return desc;
}

TextureDescriptor RenderTarget::BuildResolveTextureDescriptor( const InternalRTAttachmentDescriptor& attDesc ) noexcept
{
    TextureDescriptor desc = attDesc._texDescriptor;
    AddImageUsageFlag( desc, attDesc._type == RTAttachmentType::COLOUR
                                 ? ImageUsage::RT_COLOUR_ATTACHMENT
                                 : attDesc._type == RTAttachmentType::DEPTH_STENCIL
                                     ? ImageUsage::RT_DEPTH_STENCIL_ATTACHMENT
                                     : ImageUsage::RT_DEPTH_ATTACHMENT );
    AddImageUsageFlag( desc, ImageUsage::SHADER_READ );
    AddImageUsageFlag( desc, ImageUsage::RT_RESOLVE_TARGET );
    desc._msaaSamples = 0u;
    return desc;
}

F32& RenderTarget::depthClearValue() noexcept
{
    return _descriptor._depthValue;
}

bool RenderTarget::resize(const U16 width, const U16 height)
{
    if (_descriptor._resolution != vec2<U16>(width, height))
    {
        _descriptor._resolution.set(width, height);
        return create();
    }

    return false;
}

bool RenderTarget::resizeLayers(const U16 width, const U16 height, const U16 layerCount)
{
    DIVIDE_ASSERT(layerCount > 0u);

    bool changed = _descriptor._resolution != vec2<U16>(width, height);
    for (InternalRTAttachmentDescriptor& attDesc : _descriptor._attachments)
    {
        if (IsArrayTexture(attDesc._texDescriptor._texType) && attDesc._texDescriptor._layerCount != layerCount)
        {
            attDesc._texDescriptor._layerCount = layerCount;
            changed = true;
        }
    }

    if (changed)
    {
        _descriptor._resolution.set(width, height);
        return create();
    }

    return false;
}

U8 RenderTarget::getSampleCount() const noexcept
{
    return _descriptor._msaaSamples;
}

bool RenderTarget::updateSampleCount(U8 newSampleCount)
{
    CLAMP( newSampleCount, U8_ZERO, DisplayManager::MaxMSAASamples() );

    if (_descriptor._msaaSamples != newSampleCount)
    {
        _descriptor._msaaSamples = newSampleCount;
        return create();
    }

    return false;
}

bool RenderTarget::initAttachment(RTAttachment* att, const RTAttachmentType type, const RTColourAttachmentSlot slot)
{
    if (att->_descriptor._externalAttachment == nullptr)
    {
        ResourcePtr<Texture> attTex = Get(att->texture());

        const bool shouldResize = attTex->width() != getWidth() || attTex->height() != getHeight();
        if (shouldResize)
        {
            attTex->createWithData( {}, vec2<U16>(getWidth(), getHeight()), {});
        }

        ResourcePtr<Texture> attRenderTex = Get( att->renderTexture() );
        const bool updateSampleCount = attRenderTex->descriptor()._msaaSamples != _descriptor._msaaSamples;
        if (updateSampleCount)
        {
            attRenderTex->setSampleCount(_descriptor._msaaSamples);
        }
    }

    att->changed(false);
    _attachmentsUsed[type == RTAttachmentType::COLOUR ? to_base(slot) : RT_DEPTH_ATTACHMENT_IDX] = true;
    _attachmentsAutoResolve[type == RTAttachmentType::COLOUR ? to_base(slot) : RT_DEPTH_ATTACHMENT_IDX] = autoResolveAttachment( att );

    return true;
}

}; //namespace Divide
