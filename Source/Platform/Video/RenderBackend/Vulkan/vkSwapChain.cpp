// Copyright (c) 2026 DIVIDE-Studio

#include "Headers/vkSwapChain.h"
#include "Headers/vkDevice.h"

#include "Core/Headers/RenderSmokeTest.h"
#include "Utility/Headers/Localization.h"

#include "Platform/Headers/DisplayWindow.h"
#include "Platform/Video/Headers/GFXDevice.h"

namespace Divide {

    namespace
    {
        [[nodiscard]] constexpr const char* PresentModeName( const VkPresentModeKHR mode ) noexcept
        {
            switch ( mode )
            {
                case VK_PRESENT_MODE_IMMEDIATE_KHR:    return "IMMEDIATE";
                case VK_PRESENT_MODE_MAILBOX_KHR:      return "MAILBOX";
                case VK_PRESENT_MODE_FIFO_KHR:         return "FIFO";
                case VK_PRESENT_MODE_FIFO_RELAXED_KHR: return "FIFO_RELAXED";
                default: break;
            }

            return "OTHER";
        }
    }

    VKSwapChain::VKSwapChain( VK_API& context, const VKDevice& device, const DisplayWindow& window, const bool smokeReadback )
        : _context(context)
        , _device(device)
        , _window(window)
        , _smokeReadback(smokeReadback)
    {
        const auto& windowDimensions = _window.getDrawableSize();
        surfaceExtent({ windowDimensions.width, windowDimensions.height } );
    }

    VKSwapChain::~VKSwapChain()
    {
        destroy();
        const VkDevice device = _device.getVKDevice();
        if ( _graphicsTimeline != VK_NULL_HANDLE )
        {
            vkDestroySemaphore( device, _graphicsTimeline, nullptr );
        }
        if ( _computeTimeline != VK_NULL_HANDLE )
        {
            vkDestroySemaphore( device, _computeTimeline, nullptr );
        }
    }
    
    void VKSwapChain::destroy() 
    {
        _activeFrame = nullptr;
        _swapChain.destroy_image_views(_swapchainImageViews);

        if ( _swapChain.swapchain != VK_NULL_HANDLE )
        {
            const VkDevice device = _device.getVKDevice();
            const VkCommandPool pool = _device.getQueue(QueueType::GRAPHICS)._pool;
            for (FrameData& frameData : _frames)
            {
                if ( frameData._commandBuffer != VK_NULL_HANDLE )
                {
                    vkFreeCommandBuffers(device, pool, 1u, &frameData._commandBuffer);
                }
                if ( frameData._spareCommandBuffer != VK_NULL_HANDLE )
                {
                    vkFreeCommandBuffers( device, pool, 1u, &frameData._spareCommandBuffer );
                }
                if ( frameData._computeCommandBuffer != VK_NULL_HANDLE )
                {
                    vkFreeCommandBuffers( device,
                                          _device.getQueue( QueueType::COMPUTE )._pool,
                                          1u,
                                          &frameData._computeCommandBuffer );
                }
                if ( frameData._computeTimestampPool != VK_NULL_HANDLE )
                {
                    vkDestroyQueryPool( device, frameData._computeTimestampPool, nullptr );
                }
                vkDestroySemaphore(device, frameData._presentSemaphore, nullptr);
                vkDestroyFence(device, frameData._renderFence._handle, nullptr);
                if ( frameData._timestampPool != VK_NULL_HANDLE )
                {
                    vkDestroyQueryPool( device, frameData._timestampPool, nullptr );
                }
            }
            _frames.clear();
            vkb::destroy_swapchain(_swapChain);
            _swapChain.swapchain = VK_NULL_HANDLE;

            for (VkSemaphore& semaphore : _renderSemaphores)
            {
                if ( semaphore != VK_NULL_HANDLE )
                {
                    vkDestroySemaphore(device, semaphore, nullptr);
                }
            }
            _renderSemaphores.clear();
        }
        _swapchainImages.clear();
        _swapchainImageViews.clear();
        _swapchainImagePresented.clear();
    }

    ErrorCode VKSwapChain::create(const bool vSync, const bool adaptiveSync, VkSurfaceKHR targetSurface)
    {
        PROFILE_SCOPE_AUTO( Profiler::Category::Graphics );

        vkb::SwapchainBuilder swapchainBuilder{ _device.getPhysicalDevice(),
                                                _device.getDevice(),
                                                targetSurface,
                                                _device.getQueue(QueueType::GRAPHICS )._index,
                                                _device.getPresentQueueIndex()};

        if ( _swapChain.swapchain != VK_NULL_HANDLE )
        {
            swapchainBuilder.set_old_swapchain( _swapChain );
        }

        if ( _smokeReadback )
        {
            VkSurfaceCapabilitiesKHR capabilities{};
            const VkResult capabilitiesResult = vkGetPhysicalDeviceSurfaceCapabilitiesKHR( _device.getVKPhysicalDevice(),
                                                                                           targetSurface, &capabilities );
            if ( capabilitiesResult == VK_ERROR_DEVICE_LOST )
            {
                ReportVulkanDeviceLost( "vkGetPhysicalDeviceSurfaceCapabilitiesKHR" );
            }
            if ( capabilitiesResult != VK_SUCCESS )
            {
                char detail[128]{};
                std::snprintf( detail, sizeof( detail ), "Surface capability query failed: %d", to_I32( capabilitiesResult ) );
                RenderSmokeTest::Fail( "window_capture", detail, RenderSmokeTest::CAPTURE_FAILURE_EXIT );
            }
            if ( ( capabilities.supportedUsageFlags & VK_IMAGE_USAGE_TRANSFER_SRC_BIT ) == 0u )
            {
                RenderSmokeTest::Fail( "window_capture", "The main swapchain does not support transfer-source readback",
                                       RenderSmokeTest::CAPTURE_FAILURE_EXIT );
            }
            swapchainBuilder.add_image_usage_flags( VK_IMAGE_USAGE_TRANSFER_SRC_BIT );
        }

        // Prefer sRGB formats so the hardware encodes our linear output on write (same as OpenGL's GL_FRAMEBUFFER_SRGB).
        // Note: vk-bootstrap's set_desired_format() inserts at the front of the list, so add everything as ordered fallbacks instead.
        // If only UNORM formats are available, isSRGB() reports false and the final screen pass encodes to sRGB in the shader.
        swapchainBuilder.add_fallback_format( { VK_FORMAT_B8G8R8A8_SRGB, VK_COLOR_SPACE_SRGB_NONLINEAR_KHR } )
                        .add_fallback_format( { VK_FORMAT_R8G8B8A8_SRGB, VK_COLOR_SPACE_SRGB_NONLINEAR_KHR } )
                        .add_fallback_format( { VK_FORMAT_A2B10G10R10_UNORM_PACK32, VK_COLOR_SPACE_SRGB_NONLINEAR_KHR } )
                        .add_fallback_format( { VK_FORMAT_A2R10G10B10_UNORM_PACK32, VK_COLOR_SPACE_SRGB_NONLINEAR_KHR } )
                        .add_fallback_format( { VK_FORMAT_B8G8R8A8_UNORM, VK_COLOR_SPACE_SRGB_NONLINEAR_KHR } )
                        .add_fallback_format( { VK_FORMAT_R8G8B8A8_UNORM, VK_COLOR_SPACE_SRGB_NONLINEAR_KHR } );

        const auto [desiredPresentMode, fallbackPresentMode] = PresentModePreference( vSync, adaptiveSync );
        auto vkbSwapchain = swapchainBuilder.set_desired_present_mode( desiredPresentMode )
                                            .add_fallback_present_mode( fallbackPresentMode )
                                            .set_desired_extent( surfaceExtent().width, surfaceExtent().height )
                                            .build();


        if ( !vkbSwapchain )
        {
            Console::errorfn( LOCALE_STR( "ERROR_VK_INIT" ), vkbSwapchain.error().message().c_str() );
            destroy();
            return ErrorCode::VK_OLD_HARDWARE;
        }

        destroy();

        _swapChain = vkbSwapchain.value();
        _swapchainImages = _swapChain.get_images().value();
        _swapchainImageViews = _swapChain.get_image_views().value();
        _swapchainImagePresented.assign(_swapchainImages.size(), 0u);
        _frames.resize(FrameSlotCount());
        _renderSemaphores.resize(_swapchainImages.size());

        if ( _swapChain.image_format == VK_FORMAT_UNDEFINED )
        {
            return ErrorCode::VK_SURFACE_CREATE;
        }

        // Report the mode the driver actually granted (IMMEDIATE/RELAXED may fall back to FIFO), but only when it or the request changed,
        // so that swapchain recreation on resize does not repeat it.
        const PresentModeReport presentModeReport{ _swapChain.present_mode, vSync, adaptiveSync };
        if ( ShouldReportPresentMode( _lastPresentModeReport, presentModeReport ) )
        {
            _lastPresentModeReport = presentModeReport;
            Console::printfn( "Vulkan swapchain present mode: {} (VSync requested: {}, adaptiveSync requested: {})",
                              PresentModeName( _swapChain.present_mode ), vSync, adaptiveSync );
            if ( !vSync && _swapChain.present_mode == VK_PRESENT_MODE_FIFO_KHR )
            {
                Console::warnfn( "Vulkan IMMEDIATE present mode is unavailable: presentation is synchronised to the display refresh rate" );
            }
            if ( vSync && adaptiveSync && _swapChain.present_mode != VK_PRESENT_MODE_FIFO_RELAXED_KHR )
            {
                Console::warnfn( LOCALE_STR( "WARN_VK_ADAPTIVE_SYNC_NOT_SUPPORTED" ) );
            }
        }

        const VkSemaphoreCreateInfo semaphoreCreateInfo = vk::semaphoreCreateInfo();
        const VkFenceCreateInfo fenceCreateInfo = vk::fenceCreateInfo( VK_FENCE_CREATE_SIGNALED_BIT );
        const VkCommandBufferAllocateInfo cmdAllocInfo = vk::commandBufferAllocateInfo( _device.getQueue( QueueType::GRAPHICS)._pool, VK_COMMAND_BUFFER_LEVEL_PRIMARY, 1u );

        const VkDevice device = _device.getVKDevice();
        {
            const U32 graphicsFamily = _device.getQueue( QueueType::GRAPHICS )._index;
            U32 familyCount = 0u;
            vkGetPhysicalDeviceQueueFamilyProperties( _device.getVKPhysicalDevice(), &familyCount, nullptr );
            vector<VkQueueFamilyProperties> families( familyCount );
            vkGetPhysicalDeviceQueueFamilyProperties( _device.getVKPhysicalDevice(), &familyCount, families.data() );
            _timestampValidBits = graphicsFamily < familyCount ? families[graphicsFamily].timestampValidBits : 0u;

            const bool usesAsyncCompute = _device.usesAsyncCompute();
            const U32 computeFamily     = _device.getQueue( QueueType::COMPUTE )._index;
            _computeTimestampValidBits  = usesAsyncCompute && computeFamily < familyCount ? families[computeFamily].timestampValidBits : 0u;
            if ( usesAsyncCompute && _graphicsTimeline == VK_NULL_HANDLE )
            {
                VkSemaphoreTypeCreateInfo timelineInfo{ .sType = VK_STRUCTURE_TYPE_SEMAPHORE_TYPE_CREATE_INFO };
                timelineInfo.semaphoreType = VK_SEMAPHORE_TYPE_TIMELINE;
                VkSemaphoreCreateInfo semaphoreInfo = vk::semaphoreCreateInfo();
                semaphoreInfo.pNext = &timelineInfo;
                VK_CHECK( vkCreateSemaphore( device, &semaphoreInfo, nullptr, &_graphicsTimeline ) );
                VK_CHECK( vkCreateSemaphore( device, &semaphoreInfo, nullptr, &_computeTimeline ) );
            }
            _timestampPeriodNS = _device.getPhysicalDevice().properties.limits.timestampPeriod;
            if ( _timestampPeriodNS <= 0.f )
            {
                _timestampValidBits = 0u;
            }
        }
        lastGPUTimeMS( 0.f );
        const auto creationFailed = [this]( FrameData& frame, const VkResult result, const char* operation )
        {
            frame._frameError = result;
            if ( result == VK_ERROR_DEVICE_LOST && RenderSmokeTest::Enabled() )
            {
                ReportVulkanDeviceLost( operation, &_device );
            }
            Console::errorfn( "Vulkan swapchain initialization failed during {}: {} ({})",
                              operation, VKErrorString( result ).c_str(), to_I32( result ) );
            return ErrorCode::VK_SURFACE_CREATE;
        };

        for ( size_t i = 0u; i < _frames.size(); ++i )
        {
            FrameData& frame = _frames[i];
            VkSemaphore presentSemaphore = VK_NULL_HANDLE;
            VkResult result = vkCreateSemaphore( device, &semaphoreCreateInfo, nullptr, &presentSemaphore );
            if ( result != VK_SUCCESS )
            {
                return creationFailed( frame, result, "vkCreateSemaphore (acquire)" );
            }
            frame._presentSemaphore = presentSemaphore;

            VkFence renderFence = VK_NULL_HANDLE;
            result = vkCreateFence( device, &fenceCreateInfo, nullptr, &renderFence );
            if ( result != VK_SUCCESS )
            {
                return creationFailed( frame, result, "vkCreateFence" );
            }
            frame._renderFence._handle = renderFence;

            VkCommandBuffer commandBuffer = VK_NULL_HANDLE;
            result = vkAllocateCommandBuffers( device, &cmdAllocInfo, &commandBuffer );
            if ( result != VK_SUCCESS )
            {
                return creationFailed( frame, result, "vkAllocateCommandBuffers" );
            }
            frame._commandBuffer = commandBuffer;
            frame._renderFence._tag = to_U8( i );

            if ( _timestampValidBits > 0u )
            {
                VkQueryPoolCreateInfo queryInfo{};
                queryInfo.sType = VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO;
                queryInfo.queryType = VK_QUERY_TYPE_TIMESTAMP;
                queryInfo.queryCount = TIMESTAMP_QUERIES;
                VkQueryPool timestampPool = VK_NULL_HANDLE;
                if ( vkCreateQueryPool( device, &queryInfo, nullptr, &timestampPool ) == VK_SUCCESS )
                {
                    frame._timestampPool = timestampPool;
                }
            }

            if ( _device.usesAsyncCompute() )
            {
                result = vkAllocateCommandBuffers( device, &cmdAllocInfo, &frame._spareCommandBuffer );
                if ( result != VK_SUCCESS )
                {
                    return creationFailed( frame, result, "vkAllocateCommandBuffers (after the async compute join)" );
                }
                const VkCommandBufferAllocateInfo computeAllocInfo = vk::commandBufferAllocateInfo( _device.getQueue( QueueType::COMPUTE )._pool, VK_COMMAND_BUFFER_LEVEL_PRIMARY, 1u );
                result = vkAllocateCommandBuffers( device, &computeAllocInfo, &frame._computeCommandBuffer );
                if ( result != VK_SUCCESS )
                {
                    return creationFailed( frame, result, "vkAllocateCommandBuffers (async compute)" );
                }

                if ( _computeTimestampValidBits > 0u )
                {
                    VkQueryPoolCreateInfo queryInfo{};
                    queryInfo.sType = VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO;
                    queryInfo.queryType = VK_QUERY_TYPE_TIMESTAMP;
                    queryInfo.queryCount = REGION_POINTS;
                    VkQueryPool timestampPool = VK_NULL_HANDLE;
                    if ( vkCreateQueryPool( device, &queryInfo, nullptr, &timestampPool ) == VK_SUCCESS )
                    {
                        frame._computeTimestampPool = timestampPool;
                    }
                }
            }
        }

        for (VkSemaphore& semaphore : _renderSemaphores)
        {
            VkSemaphore renderSemaphore = VK_NULL_HANDLE;
            const VkResult result = vkCreateSemaphore( device, &semaphoreCreateInfo, nullptr, &renderSemaphore );
            if ( result != VK_SUCCESS )
            {
                return creationFailed( _frames.front(), result, "vkCreateSemaphore (render finished)" );
            }
            semaphore = renderSemaphore;
        }

        const auto& windowDimensions = _window.getDrawableSize();
        surfaceExtent( VkExtent2D{ windowDimensions.width, windowDimensions.height } );

        return ErrorCode::NO_ERR;
    }

    bool VKSwapChain::ConvertSmokeReadback( const VkFormat format, const U32 width, const U32 height,
                                            const std::span<const Byte> source, const std::span<Byte> destination ) noexcept
    {
        if ( !SupportsSmokeReadback( format ) || width == 0u || height == 0u ||
             to_size( width ) > std::numeric_limits<size_t>::max() / 4u )
        {
            return false;
        }
        const size_t rowBytes = to_size( width ) * 4u;
        if ( to_size( height ) > std::numeric_limits<size_t>::max() / rowBytes )
        {
            return false;
        }
        const size_t requiredBytes = rowBytes * to_size( height );
        if ( source.size() < requiredBytes || destination.size() < requiredBytes )
        {
            return false;
        }

        const bool packed = format == VK_FORMAT_A2B10G10R10_UNORM_PACK32 ||
                            format == VK_FORMAT_A2R10G10B10_UNORM_PACK32;
        const bool swapRedBlue = format == VK_FORMAT_B8G8R8A8_UNORM || format == VK_FORMAT_B8G8R8A8_SRGB ||
                                 format == VK_FORMAT_A2R10G10B10_UNORM_PACK32;
        // The swapchain is top-down; ImageTools::SaveImage expects bottom-up RGBA.
        for ( size_t row = 0u; row < to_size( height ); ++row )
        {
            const Byte* input = source.data() + ( to_size( height ) - row - 1u ) * rowBytes;
            Byte* output = destination.data() + row * rowBytes;
            if ( !packed && !swapRedBlue )
            {
                std::memcpy( output, input, rowBytes );
                continue;
            }
            for ( size_t column = 0u; column < to_size( width ); ++column )
            {
                if ( packed )
                {
                    U32 pixel = 0u;
                    std::memcpy( &pixel, input, sizeof( pixel ) );
                    const auto channel = []( const U32 value ) { return Byte{ to_U8( ( value * 255u + 511u ) / 1023u ) }; };
                    const U32 low = pixel & 1023u;
                    const U32 high = ( pixel >> 20u ) & 1023u;
                    output[0] = channel( swapRedBlue ? high : low );
                    output[1] = channel( ( pixel >> 10u ) & 1023u );
                    output[2] = channel( swapRedBlue ? low : high );
                    output[3] = Byte{ to_U8( ( pixel >> 30u ) * 85u ) };
                }
                else
                {
                    output[0] = input[2];
                    output[1] = input[1];
                    output[2] = input[0];
                    output[3] = input[3];
                }
                input += 4u;
                output += 4u;
            }
        }
        return true;
    }

    VkImageMemoryBarrier2 VKSwapChain::SmokePresentBarrier( const VkImage image, const bool capture ) noexcept
    {
        VkImageMemoryBarrier2 barrier = vk::imageMemoryBarrier2();
        barrier.srcStageMask = VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT;
        barrier.srcAccessMask = VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT;
        barrier.dstStageMask = capture ? VK_PIPELINE_STAGE_2_ALL_TRANSFER_BIT : VK_PIPELINE_STAGE_2_BOTTOM_OF_PIPE_BIT;
        barrier.dstAccessMask = capture ? VK_ACCESS_2_TRANSFER_READ_BIT : VK_ACCESS_2_NONE;
        barrier.oldLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
        barrier.newLayout = capture ? VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL : VK_IMAGE_LAYOUT_PRESENT_SRC_KHR;
        barrier.image = image;
        barrier.subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0u, 1u, 0u, 1u };
        return barrier;
    }

    VkResult VKSwapChain::waitForFrameSlot( const U64 frameNumber ) noexcept
    {
        PROFILE_SCOPE_AUTO( Profiler::Category::Graphics );

        return WaitForFrameSlot( { _frames.data(), _frames.size() }, frameNumber, _device.getVKDevice(),
                                 []( const VkDevice device, const VkFence fence )
        {
            PROFILE_SCOPE( "Wait for fences", Profiler::Category::Graphics );
            return vkWaitForFences( device, 1u, &fence, VK_TRUE, U64_MAX );
        } );
    }

    bool VKSwapChain::frameSlotBusy( const U64 frameNumber ) const noexcept
    {
        return FrameSlotBusy( { _frames.data(), _frames.size() }, frameNumber, _device.getVKDevice(),
                              []( const VkDevice device, const VkFence fence )
        {
            return vkGetFenceStatus( device, fence );
        } );
    }

    VkResult VKSwapChain::beginFrame()
    {
        PROFILE_SCOPE_AUTO( Profiler::Category::Graphics );

        _activeFrame = nullptr;
        if ( _frames.empty() || _swapChain.swapchain == VK_NULL_HANDLE )
        {
            return VK_ERROR_OUT_OF_DATE_KHR;
        }

        const U64 frameNumber = GFXDevice::FrameCount();
        const VkResult waitResult = waitForFrameSlot( frameNumber );
        if ( waitResult != VK_SUCCESS )
        {
            return waitResult;
        }

        FrameData& frame = _frames[FrameSlotIndex( frameNumber )];
        if ( frame._presentSemaphore == VK_NULL_HANDLE || frame._commandBuffer == VK_NULL_HANDLE )
        {
            frame._frameError = VK_ERROR_INITIALIZATION_FAILED;
            return frame._frameError;
        }

        // The slot's fence has signaled, so the previous submission's timestamps are available.
        readFrameTimestamps( frame );
        if ( frame._asyncState == AsyncComputeState::RECORDING )
        {
            // An abandoned frame left its compute recording open.
            VK_CHECK( vkResetCommandBuffer( frame._computeCommandBuffer, 0u ) );
        }
        frame._asyncState = AsyncComputeState::IDLE;

        _activeFrame = &frame;
        VkResult ret = VK_ERROR_UNKNOWN;
        {
            PROFILE_SCOPE( "Acquire Next Image", Profiler::Category::Graphics );
            ret = vkAcquireNextImageKHR(_device.getVKDevice(), _swapChain.swapchain, U64_MAX, _activeFrame->_presentSemaphore, nullptr, &_swapchainImageIndex);
        }

        if ( ret == VK_SUCCESS || ret == VK_SUBOPTIMAL_KHR )
        {
            if ( _swapchainImageIndex >= _swapchainImages.size() ||
                 _swapchainImageIndex >= _swapchainImageViews.size() ||
                 _swapchainImageIndex >= _swapchainImagePresented.size() ||
                 _swapchainImageIndex >= _renderSemaphores.size() ||
                 _swapchainImages[_swapchainImageIndex] == VK_NULL_HANDLE ||
                 _swapchainImageViews[_swapchainImageIndex] == VK_NULL_HANDLE ||
                 _renderSemaphores[_swapchainImageIndex] == VK_NULL_HANDLE )
            {
                frame._frameError = VK_ERROR_INITIALIZATION_FAILED;
                _activeFrame = nullptr;
                return frame._frameError;
            }

            _currentImageRenderedThisFrame = false;
            PROFILE_SCOPE( "Begin Command Buffer", Profiler::Category::Graphics );
            //begin the command buffer recording. We will use this command buffer exactly once, so we want to let Vulkan know that
            VkCommandBufferBeginInfo cmdBeginInfo = vk::commandBufferBeginInfo( VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT );
            const VkResult beginResult = vkBeginCommandBuffer( frame._commandBuffer, &cmdBeginInfo );
            if ( beginResult != VK_SUCCESS )
            {
                frame._frameError = beginResult;
                _activeFrame = nullptr;
                return beginResult;
            }

            if ( frame._timestampPool != VK_NULL_HANDLE )
            {
                vkCmdResetQueryPool( frame._commandBuffer, frame._timestampPool, 0u, TIMESTAMP_QUERIES );
                vkCmdWriteTimestamp2( frame._commandBuffer, VK_PIPELINE_STAGE_2_TOP_OF_PIPE_BIT, frame._timestampPool, 0u );
            }
            frame._passTimestampCount = 0u;
            frame._passTimestampFrame = frameNumber;
            frame._regionPoints = 0u;
        }
        else
        {
            if ( ret != VK_ERROR_OUT_OF_DATE_KHR )
            {
                frame._frameError = ret;
            }
            _activeFrame = nullptr;
        }

        return ret;
    }

    VkResult VKSwapChain::endFrame( const VKSubmitSempahore::Container& semaphores )
    {
        PROFILE_SCOPE_AUTO( Profiler::Category::Graphics );

        if ( _activeFrame == nullptr )
        {
            return VK_ERROR_INITIALIZATION_FAILED;
        }

        // The render fence has to cover the compute work, even if nothing waited for it.
        const bool joinedLate = joinAsyncCompute();

        if ( _activeFrame->_timestampPool != VK_NULL_HANDLE )
        {
            vkCmdWriteTimestamp2( _activeFrame->_commandBuffer, VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, _activeFrame->_timestampPool, 1u );
        }

        const VkResult endResult = vkEndCommandBuffer( _activeFrame->_commandBuffer );
        if ( endResult != VK_SUCCESS )
        {
            _activeFrame->_frameError = endResult;
            return endResult;
        }

        const VkSemaphore imageRenderSemaphore = _renderSemaphores[_swapchainImageIndex];

        const VkResult submitResult = submitFrame( semaphores, imageRenderSemaphore, joinedLate );
        if ( submitResult != VK_SUCCESS )
        {
            _activeFrame->_frameError = submitResult;
            return submitResult;
        }
        _activeFrame->_submissionPending = true;
        _activeFrame->_timestampsPending = _activeFrame->_timestampPool != VK_NULL_HANDLE;

        PROFILE_VK_PRESENT( &_swapChain.swapchain );

        // this will put the image we just rendered into the visible window.
        // we want to wait on the _renderSemaphore for that, as it's necessary that drawing commands have finished before the image is displayed to the user
        VkPresentInfoKHR presentInfo = {};
        presentInfo.sType = VK_STRUCTURE_TYPE_PRESENT_INFO_KHR;
        presentInfo.pSwapchains = &_swapChain.swapchain;
        presentInfo.swapchainCount = 1;
        presentInfo.pWaitSemaphores = &imageRenderSemaphore;
        presentInfo.waitSemaphoreCount = 1;
        presentInfo.pImageIndices = &_swapchainImageIndex;

        const VkResult presentResult = _device.queuePresent( QueueType::GRAPHICS, presentInfo );
        if ( presentResult == VK_SUCCESS || presentResult == VK_SUBOPTIMAL_KHR )
        {
            markCurrentImagePresented();
        }
        else if ( presentResult != VK_ERROR_OUT_OF_DATE_KHR )
        {
            _activeFrame->_frameError = presentResult;
        }

        return presentResult;
    }

    VkCommandBuffer VKSwapChain::beginAsyncCompute() noexcept
    {
        if ( _activeFrame == nullptr || _activeFrame->_computeCommandBuffer == VK_NULL_HANDLE ||
             _activeFrame->_asyncState == AsyncComputeState::JOINED )
        {
            return VK_NULL_HANDLE;
        }

        FrameData& frame = *_activeFrame;
        if ( frame._asyncState == AsyncComputeState::IDLE )
        {
            const VkCommandBufferBeginInfo beginInfo = vk::commandBufferBeginInfo( VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT );
            if ( vkBeginCommandBuffer( frame._computeCommandBuffer, &beginInfo ) != VK_SUCCESS )
            {
                return VK_NULL_HANDLE;
            }
            if ( frame._computeTimestampPool != VK_NULL_HANDLE )
            {
                vkCmdResetQueryPool( frame._computeCommandBuffer, frame._computeTimestampPool, 0u, REGION_POINTS );
            }
            frame._asyncState = AsyncComputeState::RECORDING;
        }

        return frame._computeCommandBuffer;
    }

    bool VKSwapChain::joinAsyncCompute() noexcept
    {
        if ( _activeFrame == nullptr || _activeFrame->_asyncState != AsyncComputeState::RECORDING )
        {
            return false;
        }

        FrameData& frame = *_activeFrame;
        VK_CHECK( vkEndCommandBuffer( frame._computeCommandBuffer ) );
        VK_CHECK( vkEndCommandBuffer( frame._commandBuffer ) );
        frame._preJoinCommandBuffer = frame._commandBuffer;
        std::swap( frame._commandBuffer, frame._spareCommandBuffer );
        const VkCommandBufferBeginInfo beginInfo = vk::commandBufferBeginInfo( VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT );
        VK_CHECK( vkBeginCommandBuffer( frame._commandBuffer, &beginInfo ) );
        frame._asyncState = AsyncComputeState::JOINED;
        return true;
    }

    VkResult VKSwapChain::submitFrame( const VKSubmitSempahore::Container& semaphores, const VkSemaphore renderSemaphore, const bool joinedLate ) noexcept
    {
        FrameData& frame = *_activeFrame;
        const bool hasCompute = frame._asyncState == AsyncComputeState::JOINED;
        const bool splits = hasCompute && !joinedLate;

        const auto semaphoreInfo = []( const VkSemaphore semaphore, const U64 value, const VkPipelineStageFlags2 stages = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT )
        {
            VkSemaphoreSubmitInfo info{ .sType = VK_STRUCTURE_TYPE_SEMAPHORE_SUBMIT_INFO };
            info.semaphore = semaphore;
            info.value     = value;
            info.stageMask = stages;
            return info;
        };
        const auto commandInfo = []( const VkCommandBuffer commandBuffer )
        {
            VkCommandBufferSubmitInfo info{ .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_SUBMIT_INFO };
            info.commandBuffer = commandBuffer;
            return info;
        };

        // Reset only when submitting, so an abandoned frame leaves a signaled fence.
        VkResult result = vkResetFences( _device.getVKDevice(), 1u, &frame._renderFence._handle );
        if ( result != VK_SUCCESS )
        {
            return result;
        }

        if ( hasCompute )
        {
            // The compute work may overwrite what earlier graphics work reads.
            const VkSemaphoreSubmitInfo     wait    = semaphoreInfo( _graphicsTimeline, _graphicsTimelineValue );
            const VkSemaphoreSubmitInfo     signal  = semaphoreInfo( _computeTimeline, _computeTimelineValue + 1u );
            const VkCommandBufferSubmitInfo command = commandInfo( frame._computeCommandBuffer );
            VkSubmitInfo2 submit{ .sType = VK_STRUCTURE_TYPE_SUBMIT_INFO_2 };
            submit.waitSemaphoreInfoCount   = 1u;
            submit.pWaitSemaphoreInfos      = &wait;
            submit.commandBufferInfoCount   = 1u;
            submit.pCommandBufferInfos      = &command;
            submit.signalSemaphoreInfoCount = 1u;
            submit.pSignalSemaphoreInfos    = &signal;
            result = _device.submitToQueue( QueueType::COMPUTE, submit, VK_NULL_HANDLE );
            if ( result != VK_SUCCESS )
            {
                return result;
            }
            ++_computeTimelineValue;
        }

        fixed_vector<VkSemaphoreSubmitInfo, 8, true> waits;
        for ( const VkSemaphore semaphore : semaphores )
        {
            waits.push_back( semaphoreInfo( semaphore, 0u ) );
        }
        fixed_vector<VkSemaphoreSubmitInfo, 8, true> joinWaits;
        fixed_vector<VkSemaphoreSubmitInfo, 8, true>& lastWaits = splits ? joinWaits : waits;
        // Only the work after the join touches the swapchain image.
        lastWaits.push_back( semaphoreInfo( frame._presentSemaphore, 0u, VK_PIPELINE_STAGE_2_TRANSFER_BIT | VK_PIPELINE_STAGE_2_ALL_GRAPHICS_BIT ) );
        if ( hasCompute )
        {
            lastWaits.push_back( semaphoreInfo( _computeTimeline, _computeTimelineValue ) );
        }

        const std::array commands{ commandInfo( frame._preJoinCommandBuffer ), commandInfo( frame._commandBuffer ) };
        const std::array signals{ semaphoreInfo( renderSemaphore, 0u ), semaphoreInfo( _graphicsTimeline, _graphicsTimelineValue + 1u ) };
        const bool hasTimeline = _graphicsTimeline != VK_NULL_HANDLE;

        std::array<VkSubmitInfo2, 2u> submits{};
        submits.fill( VkSubmitInfo2{ .sType = VK_STRUCTURE_TYPE_SUBMIT_INFO_2 } );
        VkSubmitInfo2& first = submits.front();
        first.waitSemaphoreInfoCount = to_U32( waits.size() );
        first.pWaitSemaphoreInfos    = waits.data();
        first.commandBufferInfoCount = hasCompute && !splits ? 2u : 1u;
        first.pCommandBufferInfos    = hasCompute ? commands.data() : &commands.back();
        VkSubmitInfo2& last = submits[splits ? 1u : 0u];
        if ( splits )
        {
            last.waitSemaphoreInfoCount = to_U32( joinWaits.size() );
            last.pWaitSemaphoreInfos    = joinWaits.data();
            last.commandBufferInfoCount = 1u;
            last.pCommandBufferInfos    = &commands.back();
        }
        last.signalSemaphoreInfoCount = hasTimeline ? 2u : 1u;
        last.pSignalSemaphoreInfos    = signals.data();

        result = _device.submitToQueue( QueueType::GRAPHICS, std::span<const VkSubmitInfo2>{ submits.data(), splits ? 2u : 1u }, frame._renderFence._handle );
        if ( result == VK_SUCCESS )
        {
            _graphicsTimelineValue += hasTimeline ? 1u : 0u;
        }
        else if ( hasCompute )
        {
            // The fence never signals, so finish the compute work before anything frees its buffers.
            const VkResult idle = _device.waitIdle();
            DIVIDE_UNUSED( idle ); // The caller handles the failed submission
        }
        return result;
    }

    void VKSwapChain::readFrameTimestamps( FrameData& frame ) noexcept
    {
        _lastPassTimestampCount = 0u;
        if ( !frame._timestampsPending )
        {
            return;
        }
        frame._timestampsPending = false;

        std::array<U64, 2u + GPU_PASS_TIMESTAMP_CAPACITY> timestamps{};
        const U32 passCount = std::min( frame._passTimestampCount, GPU_PASS_TIMESTAMP_CAPACITY );
        const VkResult result = vkGetQueryPoolResults( _device.getVKDevice(), frame._timestampPool, 0u, 2u + passCount,
                                                       sizeof( U64 ) * ( 2u + passCount ), timestamps.data(), sizeof( U64 ),
                                                       VK_QUERY_RESULT_64_BIT );
        if ( result == VK_SUCCESS )
        {
            lastGPUTimeMS( TimestampDeltaMS( timestamps[0], timestamps[1], _timestampValidBits, _timestampPeriodNS ) );
            for ( U32 i = 0u; i < passCount; ++i )
            {
                _lastPassTimestampsMS[i] = TimestampDeltaMS( timestamps[2], timestamps[2u + i], _timestampValidBits, _timestampPeriodNS );
            }
            _lastPassTimestampCount = passCount;
            _lastPassTimestampFrame = frame._passTimestampFrame;
        }

        readRegionTimestamps( frame );
    }

    void VKSwapChain::readRegionTimestamps( const FrameData& frame ) noexcept
    {
        if ( frame._regionPoints != REGION_POINTS )
        {
            return;
        }

        std::array<U64, REGION_POINTS> ticks{};
        const VkResult result = vkGetQueryPoolResults( _device.getVKDevice(),
                                                       frame._regionOnCompute ? frame._computeTimestampPool : frame._timestampPool,
                                                       frame._regionOnCompute ? 0u : REGION_QUERY,
                                                       REGION_POINTS,
                                                       sizeof( ticks ),
                                                       ticks.data(),
                                                       sizeof( U64 ),
                                                       VK_QUERY_RESULT_64_BIT );
        if ( result != VK_SUCCESS )
        {
            return;
        }

        if ( _regionTimingWrites - _regionTimingReads == _regionTimings.size() )
        {
            ++_regionTimingReads;
        }
        const auto between = [&]( const GFX::RegionPoint begin, const GFX::RegionPoint end )
        {
            return TimestampDeltaMS( ticks[to_base( begin )], ticks[to_base( end )], frame._regionOnCompute ? _computeTimestampValidBits : _timestampValidBits, _timestampPeriodNS );
        };
        _regionTimings[_regionTimingWrites++ % _regionTimings.size()] = RegionTiming
        {
            ._outerMS = between( GFX::RegionPoint::BEGIN, GFX::RegionPoint::END ),
            ._innerMS = between( GFX::RegionPoint::INNER_BEGIN, GFX::RegionPoint::INNER_END ),
            ._tag = frame._regionTag,
            ._overlapped = frame._regionOnCompute
        };
    }

    void VKSwapChain::writeRegionTimestamp( const VkCommandBuffer cmdBuffer, const GFX::RegionPoint point, const U32 tag ) noexcept
    {
        if ( _activeFrame == nullptr )
        {
            return;
        }

        FrameData& frame = *_activeFrame;
        const U32 index = to_base( point );
        const bool onCompute = cmdBuffer == frame._computeCommandBuffer;
        if ( frame._regionPoints == 0u )
        {
            frame._regionTag = tag;
            frame._regionOnCompute = onCompute;
        }
        const VkQueryPool pool = onCompute ? frame._computeTimestampPool : frame._timestampPool;
        if ( pool == VK_NULL_HANDLE || index != frame._regionPoints || tag != frame._regionTag || onCompute != frame._regionOnCompute )
        {
            return;
        }
        vkCmdWriteTimestamp2( cmdBuffer, VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, pool, ( onCompute ? 0u : REGION_QUERY ) + index );
        ++frame._regionPoints;
    }

    bool VKSwapChain::readRegionTiming( RegionTiming& timingOut ) noexcept
    {
        if ( _regionTimingReads == _regionTimingWrites )
        {
            return false;
        }
        timingOut = _regionTimings[_regionTimingReads++ % _regionTimings.size()];
        return true;
    }

    void VKSwapChain::writePassTimestamp( const U32 index ) noexcept
    {
        if ( _activeFrame == nullptr || _activeFrame->_timestampPool == VK_NULL_HANDLE || index >= GPU_PASS_TIMESTAMP_CAPACITY ) [[unlikely]]
        {
            return;
        }

        // Unwritten queries in the range would make the non-waiting readback return VK_NOT_READY, so indices must be dense.
        DIVIDE_ASSERT( index == _activeFrame->_passTimestampCount );
        vkCmdWriteTimestamp2( _activeFrame->_commandBuffer, VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, _activeFrame->_timestampPool, 2u + index );
        _activeFrame->_passTimestampCount = index + 1u;
    }

    U32 VKSwapChain::readPassTimestamps( const std::span<F32> outMS, U64& frameNumberOut ) const noexcept
    {
        const U32 count = std::min( _lastPassTimestampCount, to_U32( outMS.size() ) );
        std::copy_n( _lastPassTimestampsMS.begin(), count, outMS.begin() );
        frameNumberOut = _lastPassTimestampFrame;
        return count;
    }

    vkb::Swapchain& VKSwapChain::getSwapChain() noexcept
    {
        return _swapChain;
    }

    VkImage VKSwapChain::getCurrentImage() const noexcept
    {
        return _swapchainImages[_swapchainImageIndex];
    }

    VkImageView VKSwapChain::getCurrentImageView() const noexcept
    {
        return _swapchainImageViews[_swapchainImageIndex];
    }

    bool VKSwapChain::isSRGB() const noexcept
    {
        switch ( _swapChain.image_format )
        {
            case VK_FORMAT_B8G8R8A8_SRGB:
            case VK_FORMAT_R8G8B8A8_SRGB:
            case VK_FORMAT_A8B8G8R8_SRGB_PACK32:
            case VK_FORMAT_B8G8R8_SRGB:
            case VK_FORMAT_R8G8B8_SRGB:
                return true;
            default:
                break;
        }

        return false;
    }

    bool VKSwapChain::currentImageWasPresented() const noexcept
    {
        return _swapchainImagePresented[_swapchainImageIndex] != 0u;
    }

    bool VKSwapChain::currentImageWasRenderedThisFrame() const noexcept
    {
        return _currentImageRenderedThisFrame;
    }

    void VKSwapChain::markCurrentImagePresented() noexcept
    {
        _swapchainImagePresented[_swapchainImageIndex] = 1u;
    }

    void VKSwapChain::markCurrentImageRenderedThisFrame() noexcept
    {
        _currentImageRenderedThisFrame = true;
    }

    bool VKSwapChain::getFrameData(FrameData*& dataOut) const noexcept
    {
        dataOut = _activeFrame;
        return dataOut != nullptr;
    }

    VkFence VKSwapChain::activeFrameFence() const noexcept
    {
        return _activeFrame != nullptr ? _activeFrame->_renderFence._handle : VK_NULL_HANDLE;
    }
}; //namespace Divide
