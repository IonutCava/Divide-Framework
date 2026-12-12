/*
   Copyright (c) 2018-2026 DIVIDE-Studio
   Copyright (c) 2009-2026 Ionut Cava

   This file is part of DIVIDE Framework.

   Permission is hereby granted, free of charge, to any person obtaining a copy
   of this software
   and associated documentation files (the "Software"), to deal in the Software
   without restriction,
   including without limitation the rights to use, copy, modify, merge, publish,
   distribute, sublicense,
   and/or sell copies of the Software, and to permit persons to whom the
   Software is furnished to do so,
   subject to the following conditions:

   The above copyright notice and this permission notice shall be included in
   all copies or substantial portions of the Software.

   THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
   IMPLIED,
   INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY, FITNESS FOR A
   PARTICULAR PURPOSE AND NONINFRINGEMENT.
   IN NO EVENT SHALL THE AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM,
   DAMAGES OR OTHER LIABILITY,
   WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM, OUT OF OR
   IN CONNECTION WITH THE SOFTWARE
   OR THE USE OR OTHER DEALINGS IN THE SOFTWARE.

 */

#pragma once
#ifndef VK_FRAME_BUFFER_H
#define VK_FRAME_BUFFER_H

#include "Platform/Video/Buffers/RenderTarget/Headers/RenderTarget.h"

#include <vulkan/vulkan_core.h>

namespace Divide
{
    namespace Attorney
    {
        class VKAPIRenderTarget;
    }

    class VK_API;
    class GFXDevice;
    class vkTexture;

    class vkRenderTarget final : public RenderTarget
    {
        friend class Attorney::VKAPIRenderTarget;

    public:
        vkRenderTarget(GFXDevice& context, const RenderTargetDescriptor& descriptor);

        static constexpr void ResetAttachmentInfo(VkRenderingAttachmentInfo& info) noexcept
        {
            info = {};
            info.sType = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO;
            info.imageLayout = VK_IMAGE_LAYOUT_ATTACHMENT_OPTIMAL;
        }

        static constexpr void ConfigureAttachmentLoadStore(VkRenderingAttachmentInfo& info,
                                                           const bool clear,
                                                           const bool resolveMSAA,
                                                           const bool keepMSAAData) noexcept
        {
            info.loadOp = clear ? VK_ATTACHMENT_LOAD_OP_CLEAR : VK_ATTACHMENT_LOAD_OP_LOAD;
            info.storeOp = resolveMSAA && !keepMSAAData ? VK_ATTACHMENT_STORE_OP_DONT_CARE
                                                        : VK_ATTACHMENT_STORE_OP_STORE;
        }

        [[nodiscard]] static constexpr RTUsageTracker::Layout ResolveTargetUsage(const bool toWrite) noexcept
        {
            return toWrite ? RTUsageTracker::Layout::ATTACHMENT : RTUsageTracker::Layout::SHADER_READ;
        }

        [[nodiscard]] static constexpr VkImageSubresourceRange GetAttachmentTransitionRange( const VkImageAspectFlags aspect, const U16 mipLevel ) noexcept
        {
            return { aspect, mipLevel, 1u, 0u, VK_REMAINING_ARRAY_LAYERS };
        }

        [[nodiscard]] static bool GetAttachmentLayerRange( const DrawLayerEntry& entry, U16 layerCount, bool isCube, SubRange& rangeOut ) noexcept;

        [[nodiscard]] bool create() override;

        PROPERTY_R_IW(VkRenderingInfo, renderingInfo);

    protected:
        void begin(VkCommandBuffer cmdBuffer, const RTDrawDescriptor& descriptor, const RTClearDescriptor& clearPolicy, VkPipelineRenderingCreateInfo& pipelineRenderingCreateInfoOut);
        void end(VkCommandBuffer cmdBuffer, const RTTransitionMask& mask );
        void blitFrom( VkCommandBuffer cmdBuffer, vkRenderTarget* source, const RTBlitParams& params ) noexcept;
        void transitionAttachments( VkCommandBuffer cmdBuffer, const RTDrawDescriptor& descriptor, const RTTransitionMask& transitionMask, bool toWrite );
        bool initAttachment(RTAttachment* att, RTAttachmentType type, RTColourAttachmentSlot slot) override;
        VkImageSubresourceRange computeAttachmentSubresourceRange( const U8 slotIndex, bool resolve ) const noexcept;
    private:
        std::array<VkRenderingAttachmentInfo, to_base(RTColourAttachmentSlot::COUNT)> _colourAttachmentInfo{};
        VkRenderingAttachmentInfo _depthAttachmentInfo{};
        VkRenderingAttachmentInfo _stencilAttachmentInfo{};
        
        std::array<VkFormat, to_base( RTColourAttachmentSlot::COUNT )> _colourAttachmentFormats{};

        std::array<VkRenderingAttachmentInfo, to_base( RTColourAttachmentSlot::COUNT )> _stagingColourAttachmentInfo{};

        RTDrawDescriptor _previousPolicy;

        struct RenderInfoState
        {
            U16 _mipLevel{ 0u };
        } _renderInfoState;
    };

    namespace Attorney
    {
        class VKAPIRenderTarget
        {
            static void begin(vkRenderTarget& rt, VkCommandBuffer cmdBuffer, const RTDrawDescriptor& descriptor, const RTClearDescriptor& clearPolicy, VkPipelineRenderingCreateInfo& pipelineRenderingCreateInfoOut)
            {
                rt.begin(cmdBuffer, descriptor, clearPolicy, pipelineRenderingCreateInfoOut);
            }
            static void end(vkRenderTarget& rt, VkCommandBuffer cmdBuffer, const RTTransitionMask& mask )
            {
                rt.end(cmdBuffer, mask);
            }
            static void blitFrom( vkRenderTarget& rt, VkCommandBuffer cmdBuffer, vkRenderTarget* source, const RTBlitParams& params ) noexcept
            {
                rt.blitFrom(cmdBuffer, source, params );
            }
            friend class Divide::VK_API;
        };
    };  // namespace Attorney
} //namespace Divide

#endif //VK_FRAME_BUFFER_H
