// Copyright (c) 2026 DIVIDE-Studio
// Copyright (c) 2009-2026 Ionut Cava

#include "Headers/vkBufferImpl.h"
#include "Utility/Headers/Localization.h"
#include "Platform/Video/Headers/GFXDevice.h"
#include "Platform/Video/Headers/LockManager.h"
#include "Platform/Video/RenderBackend/Vulkan/Headers/vkDevice.h"
#include "Platform/Video/RenderBackend/Vulkan/Headers/VKWrapper.h"

namespace Divide
{
    namespace
    {
        std::atomic_uint g_bufferCount{ 0u };
    }

    VertexInputDescription getVertexDescription( const AttributeMap& vertexFormat, const AttributeFlags& shaderInputs )
    {
        VertexInputDescription description;

        for ( const VertexBinding& vertBinding : vertexFormat._vertexBindings )
        {
            VkVertexInputBindingDescription mainBinding = {};
            mainBinding.binding = vertBinding._bufferBindIndex;
            mainBinding.stride = to_U32( vertBinding._strideInBytes );
            mainBinding.inputRate = vertBinding._perVertexInputRate ? VK_VERTEX_INPUT_RATE_VERTEX : VK_VERTEX_INPUT_RATE_INSTANCE;

            description.bindings.push_back( mainBinding );
        }

        for ( U8 idx = 0u; idx < to_base( AttribLocation::COUNT ); ++idx )
        {
            const AttributeDescriptor& descriptor = vertexFormat._attributes[idx];
            if ( !shaderInputs[idx] || descriptor._dataType == GFXDataFormat::COUNT )
            {
                continue;
            }

            VkVertexInputAttributeDescription attribute = {};
            attribute.binding = descriptor._vertexBindingIndex;
            attribute.location = idx;
            attribute.format = VKUtil::InternalFormat( descriptor._dataType, descriptor._componentsPerElement, descriptor._normalized );
            attribute.offset = to_U32( descriptor._strideInBytes );

            description.attributes.push_back( attribute );
        }

        return description;
    }

    U32 TotalBufferCount()
    {
        return g_bufferCount.load();
    }

    VMABuffer::VMABuffer( const BufferParams params )
        : _params(params)
    {
    }

    VMABuffer::~VMABuffer()
    {
        if ( _buffer != VK_NULL_HANDLE )
        {
            VK_API::RegisterCustomAPIDelete( [buf = _buffer, alloc = _allocation]( [[maybe_unused]] VkDevice device )
                                             {
                                                 LockGuard<Mutex> w_lock( VK_API::GetStateTracker()._allocatorInstance._allocatorLock );
                                                 vmaDestroyBuffer( *VK_API::GetStateTracker()._allocatorInstance._allocator, buf, alloc );
                                                 g_bufferCount.fetch_sub(1u);
                                             }, true );
        }
    }

    vkBufferImpl::vkBufferImpl( const BufferParams& params,
                                const size_t alignedBufferSize,
                                const size_t ringQueueLength,
                                std::pair<bufferPtr, size_t> initialData,
                                const char* bufferName ) noexcept
        : VMABuffer(params)
        , _alignedBufferSize( alignedBufferSize )
        , _totalBufferSize( _alignedBufferSize * ringQueueLength )
    {
        _lockManager = std::make_unique<LockManager>();

        VkAccessFlags2 dstAccessMask = VK_ACCESS_2_NONE;
        VkPipelineStageFlags2 dstStageMask = VK_PIPELINE_STAGE_2_NONE;

        VkBufferUsageFlags usageFlags = VK_BUFFER_USAGE_TRANSFER_DST_BIT;

        switch ( _params._usageType )
        {
            case BufferUsageType::STAGING_BUFFER:
            {
                usageFlags |= VK_BUFFER_USAGE_TRANSFER_SRC_BIT;
                usageFlags &= ~VK_BUFFER_USAGE_TRANSFER_DST_BIT;
                dstAccessMask = VK_ACCESS_2_HOST_READ_BIT;
                dstStageMask = VK_PIPELINE_STAGE_2_NONE;
            } break;
            case BufferUsageType::VERTEX_BUFFER:
            {
                usageFlags |= VK_BUFFER_USAGE_VERTEX_BUFFER_BIT;
                dstAccessMask = VK_ACCESS_2_VERTEX_ATTRIBUTE_READ_BIT;
                dstStageMask = VK_PIPELINE_STAGE_2_VERTEX_INPUT_BIT;
            } break;
            case BufferUsageType::INDEX_BUFFER:
            {
                usageFlags |= VK_BUFFER_USAGE_INDEX_BUFFER_BIT;
                dstAccessMask = VK_ACCESS_2_INDEX_READ_BIT;
                dstStageMask = VK_PIPELINE_STAGE_2_VERTEX_INPUT_BIT;
            } break;
            case BufferUsageType::CONSTANT_BUFFER:
            {
                usageFlags |= VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT;
                dstAccessMask = VK_ACCESS_2_SHADER_READ_BIT;
                dstStageMask = VK_PIPELINE_STAGE_2_TOP_OF_PIPE_BIT | VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT;

                if (GFXDevice::GetDeviceInformation()._meshShading._supported)
                {
                    dstStageMask |= VK_PIPELINE_STAGE_TASK_SHADER_BIT_EXT;
                }
            } break;
            case BufferUsageType::UNBOUND_BUFFER:
            {
                usageFlags |= VK_BUFFER_USAGE_STORAGE_BUFFER_BIT;
                dstAccessMask = VK_ACCESS_2_SHADER_READ_BIT | VK_ACCESS_2_SHADER_WRITE_BIT;
                dstStageMask = VK_PIPELINE_STAGE_2_TOP_OF_PIPE_BIT | VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT;
                if (GFXDevice::GetDeviceInformation()._meshShading._supported)
                {
                    dstStageMask |= VK_PIPELINE_STAGE_TASK_SHADER_BIT_EXT;
                }
            } break;
            case BufferUsageType::COMMAND_BUFFER:
            {
                usageFlags |= VK_BUFFER_USAGE_STORAGE_BUFFER_BIT;
                usageFlags |= VK_BUFFER_USAGE_INDIRECT_BUFFER_BIT;
                dstAccessMask = VK_ACCESS_2_SHADER_READ_BIT | VK_ACCESS_2_INDIRECT_COMMAND_READ_BIT;
                dstStageMask = VK_PIPELINE_STAGE_2_TOP_OF_PIPE_BIT | VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_2_DRAW_INDIRECT_BIT;
            } break;
            default: DIVIDE_UNEXPECTED_CALL();
        }

        // Let the VMA library know that this buffer should be readable by the GPU only
        VmaAllocationCreateInfo vmaallocInfo{};
        vmaallocInfo.usage = VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE;
        vmaallocInfo.flags = 0;
        if ( _params._hostVisible )
        {
            // CPU readback needs host-visible memory that is efficient to read (cached when available), so request
            // random host access. Keeping it persistently mapped lets readBytes avoid mapping on every read.
            vmaallocInfo.flags = VMA_ALLOCATION_CREATE_HOST_ACCESS_RANDOM_BIT | VMA_ALLOCATION_CREATE_MAPPED_BIT;
        }
        else if ( _params._updateFrequency != BufferUpdateFrequency::ONCE )
        {
            // If we write to this buffer often (e.g. GPU uniform blocks), we might as well persistently map it and use
            // a lock manager to protect writes (same as GL_API's lockManager system)
            // A staging buffer is just way too slow for multiple writes per frame.
            vmaallocInfo.flags = VMA_ALLOCATION_CREATE_HOST_ACCESS_SEQUENTIAL_WRITE_BIT | VMA_ALLOCATION_CREATE_MAPPED_BIT;
        }
        // Allocate the vertex buffer (as a vb buffer and transfer destination)
        VkBufferCreateInfo bufferInfo = vk::bufferCreateInfo( usageFlags, _totalBufferSize );
        const VKDevice& device = *VK_API::GetStateTracker()._device;
        const bool isConcurrent = _params._asyncCompute && device.usesAsyncCompute();
        const std::array<U32, 3u> sharedFamilies
        {
            device.getQueue( QueueType::GRAPHICS )._index,
            device.getQueue( QueueType::COMPUTE )._index,
            device.getQueue( QueueType::TRANSFER )._index
        };
        if ( isConcurrent )
        {
            const bool transfersAlone = sharedFamilies[2] != sharedFamilies[0] && sharedFamilies[2] != sharedFamilies[1];
            bufferInfo.sharingMode           = VK_SHARING_MODE_CONCURRENT;
            bufferInfo.queueFamilyIndexCount = transfersAlone ? 3u : 2u;
            bufferInfo.pQueueFamilyIndices   = sharedFamilies.data();
        }
        {
            LockGuard<Mutex> w_lock( VK_API::GetStateTracker()._allocatorInstance._allocatorLock );
            const VmaAllocator allocator = *VK_API::GetStateTracker()._allocatorInstance._allocator;

            // Without resizable BAR the device-local, host-visible heap is a small window (often 256 MiB), so try
            // placements from best to worst instead of letting the driver fail an allocation there. Large buffers skip
            // the window outright: its budget is only an estimate and a failed allocation is reported by validation.
            // Budget-checked attempts skip a heap that cannot fit the buffer without calling the driver.
            VkResult result = VK_ERROR_OUT_OF_DEVICE_MEMORY;
            if ( !_params._hostVisible && _params._updateFrequency != BufferUpdateFrequency::ONCE )
            {
                VmaAllocationCreateInfo attempt = vmaallocInfo;
                attempt.flags |= VMA_ALLOCATION_CREATE_WITHIN_BUDGET_BIT;
                if ( to_size( _totalBufferSize ) <= VK_API::GetStateTracker()._allocatorInstance._maxMappableDeviceLocalBytes )
                {
                    // 1) Device-local memory the CPU can write directly (the BAR window, or all VRAM with resizable BAR)
                    attempt.requiredFlags = VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT | VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT;
                    result = vmaCreateBuffer( allocator, &bufferInfo, &attempt, &_buffer, &_allocation, &_allocInfo );
                }
                if ( result != VK_SUCCESS )
                {
                    const U32 unmappableDeviceLocalTypeBits = VK_API::GetStateTracker()._allocatorInstance._unmappableDeviceLocalTypeBits;
                    if ( _params._usageType == BufferUsageType::CONSTANT_BUFFER )
                    {
                        // Constant buffers (such as UniformUploadArena pages) require supportsPersistentWrites(), so
                        // fall back to host-visible system RAM instead of unmappable VRAM + staging when BAR is full.
                        attempt = vmaallocInfo;
                        attempt.usage = VMA_MEMORY_USAGE_AUTO_PREFER_HOST;
                        result = vmaCreateBuffer( allocator, &bufferInfo, &attempt, &_buffer, &_allocation, &_allocInfo );
                    }
                    else if ( unmappableDeviceLocalTypeBits != 0u )
                    {
                        // 2) Device-local memory filled through the staging buffer. Exclude the mappable window so VMA
                        //    does not pick it again for a buffer that was too large for it.
                        attempt.requiredFlags = VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT;
                        attempt.memoryTypeBits = unmappableDeviceLocalTypeBits;
                        attempt.flags |= VMA_ALLOCATION_CREATE_HOST_ACCESS_ALLOW_TRANSFER_INSTEAD_BIT;
                        result = vmaCreateBuffer( allocator, &bufferInfo, &attempt, &_buffer, &_allocation, &_allocInfo );
                    }
                }
            }
            if ( result != VK_SUCCESS )
            {
                // 3) Any memory type VMA allows, even past the reported budget
                VK_CHECK( vmaCreateBuffer( allocator, &bufferInfo, &vmaallocInfo, &_buffer, &_allocation, &_allocInfo ) );
            }

            VkMemoryPropertyFlags memPropFlags;
            vmaGetAllocationMemoryProperties( *VK_API::GetStateTracker()._allocatorInstance._allocator,
                                              _allocation,
                                              &memPropFlags );

            vmaSetAllocationName( *VK_API::GetStateTracker()._allocatorInstance._allocator, _allocation, bufferName );

            Debug::SetObjectName( VK_API::GetStateTracker()._device->getVKDevice(), (uint64_t)_buffer, VK_OBJECT_TYPE_BUFFER, bufferName );
            _isMemoryMappable = (memPropFlags & VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT) != 0u;
            _isMemoryCoherent = (memPropFlags & VK_MEMORY_PROPERTY_HOST_COHERENT_BIT) != 0u;

            g_bufferCount.fetch_add(1u);
        }

        // VMA AUTO allocations may only be mapped when host access was requested.
        const bool hasHostAccess = (vmaallocInfo.flags & (VMA_ALLOCATION_CREATE_HOST_ACCESS_SEQUENTIAL_WRITE_BIT |
                                                          VMA_ALLOCATION_CREATE_HOST_ACCESS_RANDOM_BIT)) != 0u;
        const bool useStaging = !_isMemoryMappable || !hasHostAccess;
        const bool mapTemporarily = !useStaging && _allocInfo.pMappedData == nullptr;
        Byte* mappedRange = nullptr;
        if ( useStaging )
        {
            _stagingBuffer = VKUtil::createStagingBuffer( _totalBufferSize, bufferName, false );
            mappedRange = (Byte*)_stagingBuffer->_allocInfo.pMappedData;
        }
        else if ( mapTemporarily )
        {
            void* mappedData = nullptr;
            LockGuard<Mutex> w_lock( VK_API::GetStateTracker()._allocatorInstance._allocatorLock );
            VK_CHECK( vmaMapMemory( *VK_API::GetStateTracker()._allocatorInstance._allocator, _allocation, &mappedData ) );
            mappedRange = static_cast<Byte*>( mappedData );
        }
        else
        {
            mappedRange = (Byte*)_allocInfo.pMappedData;
        }

        const size_t localDataSize = initialData.second > 0 ? initialData.second : _alignedBufferSize;
        for ( U32 i = 0u; i < ringQueueLength; ++i )
        {
            if ( initialData.first == nullptr )
            {
                memset( &mappedRange[i * _alignedBufferSize], 0, _alignedBufferSize );
            }
            else
            {
                memcpy( &mappedRange[i * _alignedBufferSize], initialData.first, localDataSize );
            }

        }

        if ( useStaging || !_isMemoryCoherent || mapTemporarily )
        {
            LockGuard<Mutex> w_lock( VK_API::GetStateTracker()._allocatorInstance._allocatorLock );
            if ( useStaging || !_isMemoryCoherent )
            {
                VK_CHECK( vmaFlushAllocation( *VK_API::GetStateTracker()._allocatorInstance._allocator,
                                              useStaging ? _stagingBuffer->_allocation : _allocation,
                                              0u,
                                              _totalBufferSize ) );
            }
            if ( mapTemporarily )
            {
                vmaUnmapMemory( *VK_API::GetStateTracker()._allocatorInstance._allocator, _allocation );
            }
        }

        if ( useStaging )
        {
            const auto scopeName = Util::StringFormat( "Immediate Buffer Upload [ {} ]", bufferName );

            // Queue a command to copy from the staging buffer to the vertex buffer
            VKTransferQueue::TransferRequest request{};
            request.srcOffset = 0u;
            request.dstOffset = 0u;
            request.size = _totalBufferSize;
            request.srcBuffer = _stagingBuffer->_buffer;
            request.dstBuffer = _buffer;
            request.dstAccessMask = dstAccessMask;
            request.dstStageMask = dstStageMask;
            VK_API::SubmitUpload( [&request, isConcurrent]( VkCommandBuffer cmd, const VKUploadFamilies& families )
            {
                if ( !families.transfersOwnership() )
                {
                    VK_API::SubmitTransferRequest( request, cmd );
                    return;
                }

                // The buffer was just created, so the copy needs no barrier before it, and the transfer queue cannot name
                // the stages that will read it: those belong to the acquire.
                const VkBufferCopy2 copy
                {
                    .sType = VK_STRUCTURE_TYPE_BUFFER_COPY_2,
                    .srcOffset = request.srcOffset,
                    .dstOffset = request.dstOffset,
                    .size = request.size
                };
                const VkCopyBufferInfo2 copyInfo
                {
                    .sType = VK_STRUCTURE_TYPE_COPY_BUFFER_INFO_2,
                    .srcBuffer = request.srcBuffer,
                    .dstBuffer = request.dstBuffer,
                    .regionCount = 1u,
                    .pRegions = &copy
                };
                vkCmdCopyBuffer2( cmd, &copyInfo );

                // The semaphore between the queues already makes the copy visible to graphics
                if ( isConcurrent || !families.transfersBufferOwnership() )
                {
                    return;
                }

                VkBufferMemoryBarrier2 release{};
                PrepareTransferRequest( request, false, release );
                MakeQueueRelease( release, families._copy, families._graphics );
                VkDependencyInfo dependencyInfo = vk::dependencyInfo();
                dependencyInfo.bufferMemoryBarrierCount = 1u;
                dependencyInfo.pBufferMemoryBarriers = &release;
                vkCmdPipelineBarrier2( cmd, &dependencyInfo );
            },
            [&request, isConcurrent]( VkCommandBuffer cmd, const VKUploadFamilies& families )
            {
                if ( isConcurrent || !families.transfersBufferOwnership() )
                {
                    return;
                }

                VkBufferMemoryBarrier2 acquire{};
                PrepareTransferRequest( request, false, acquire );
                MakeQueueAcquire( acquire, families._copy, families._graphics );
                VkDependencyInfo dependencyInfo = vk::dependencyInfo();
                dependencyInfo.bufferMemoryBarrierCount = 1u;
                dependencyInfo.pBufferMemoryBarriers = &acquire;
                VK_PROFILE( vkCmdPipelineBarrier2, cmd, &dependencyInfo );
            }, scopeName.c_str() );
        }

        if ( _params._updateFrequency == BufferUpdateFrequency::ONCE || _isMemoryMappable)
        {
            _stagingBuffer.reset();
        }
        else
        {
            // Keep a full-ring _totalBufferSize staging buffer for disjoint ring-slot slices, but allocate a fresh
            // buffer here so the initial upload's staging allocation retires through deferred deletion instead of
            // racing with an immediate dynamic write (which has no BufferLock covering the constructor's async copy).
            _stagingBuffer = VKUtil::createStagingBuffer( _totalBufferSize, bufferName, false );
        }
    }

    BufferLock vkBufferImpl::writeBytes( const BufferRange<> range,
                                         VkAccessFlags2 dstAccessMask,
                                         VkPipelineStageFlags2 dstStageMask,
                                         const bufferPtr data)
    {

        Byte* mappedRange = nullptr;
        const size_t mappedOffset = range._startOffset;
        if ( !_isMemoryMappable )
        {
            DIVIDE_GPU_ASSERT(_stagingBuffer != nullptr && _stagingBuffer->_params._elementSize >= mappedOffset + range._length);
            mappedRange = (Byte*)_stagingBuffer->_allocInfo.pMappedData;
        }
        else
        {
            mappedRange = (Byte*)_allocInfo.pMappedData;
        }

        if ( data == nullptr )
        {
            memset( &mappedRange[mappedOffset], 0, range._length );
        }
        else
        {
            memcpy( &mappedRange[mappedOffset], data, range._length );
        }

        if ( !_isMemoryMappable || !_isMemoryCoherent )
        {
            LockGuard<Mutex> w_lock( VK_API::GetStateTracker()._allocatorInstance._allocatorLock );
            const VkResult flushResult = vmaFlushAllocation( *VK_API::GetStateTracker()._allocatorInstance._allocator,
                                                             _isMemoryMappable ? _allocation : _stagingBuffer->_allocation,
                                                             mappedOffset,
                                                             range._length );
            if ( flushResult != VK_SUCCESS )
            {
                VK_CHECK( flushResult );
                return {};
            }
        }

        BufferLock ret = {
            ._range = range,
            ._type = BufferSyncUsage::CPU_WRITE_TO_GPU_READ,
            ._buffer = this
        };

        if ( !_isMemoryMappable )
        {
            // Queue a command to copy from the staging buffer to the vertex buffer
            VKTransferQueue::TransferRequest request{};
            request.srcOffset = mappedOffset;
            request.dstOffset = range._startOffset;
            request.size = range._length;
            request.srcBuffer = _stagingBuffer->_buffer;
            request.dstBuffer = _buffer;
            request.dstAccessMask = dstAccessMask;
            request.dstStageMask = dstStageMask;
            VK_API::RegisterTransferRequest( request );
        }

        return ret;
    }

    void vkBufferImpl::readBytes( const BufferRange<> range, std::pair<bufferPtr, size_t> outData )
    {
        // Host-visible buffers request VMA host access, so their memory is always mappable. Device-local memory
        // cannot be mapped at all; reading it would need a GPU copy into a readback buffer instead.
        if ( !DIVIDE_ASSERT( _params._hostVisible && _isMemoryMappable, "vkBufferImpl::readBytes: buffer memory is not host-visible!" ) )
        {
            memset( outData.first, 0, range._length );
            return;
        }

        LockGuard<Mutex> w_lock( VK_API::GetStateTracker()._allocatorInstance._allocatorLock );
        const bool mapTemporarily = _allocInfo.pMappedData == nullptr;
        Byte* mappedRange = (Byte*)_allocInfo.pMappedData;
        if ( mapTemporarily )
        {
            void* mappedData = nullptr;
            VK_CHECK( vmaMapMemory( *VK_API::GetStateTracker()._allocatorInstance._allocator, _allocation, &mappedData ) );
            mappedRange = static_cast<Byte*>( mappedData );
        }

        if ( !_isMemoryCoherent )
        {
            // Make GPU writes (already made available to the host domain by a HOST_READ barrier) visible to the CPU.
            VK_CHECK( vmaInvalidateAllocation( *VK_API::GetStateTracker()._allocatorInstance._allocator,
                                               _allocation,
                                               range._startOffset,
                                               range._length ) );
        }

        memcpy( outData.first, &mappedRange[range._startOffset], range._length );

        if ( mapTemporarily )
        {
            vmaUnmapMemory( *VK_API::GetStateTracker()._allocatorInstance._allocator, _allocation );
        }
    }

    namespace VKUtil
    {

        VMABuffer_uptr createStagingBuffer( const size_t size, const std::string_view bufferName, const bool isCopySource )
        {
            BufferParams params{};
            params._usageType = BufferUsageType::STAGING_BUFFER;
            params._updateFrequency = BufferUpdateFrequency::OFTEN;
            params._elementCount = 1u;
            params._elementSize = size;

            VMABuffer_uptr ret = std::make_unique<VMABuffer>( params );

            VmaAllocationCreateInfo vmaallocInfo = {};
            vmaallocInfo.usage = VMA_MEMORY_USAGE_AUTO;
            vmaallocInfo.flags = (isCopySource ? VMA_ALLOCATION_CREATE_HOST_ACCESS_RANDOM_BIT
                                              : VMA_ALLOCATION_CREATE_HOST_ACCESS_SEQUENTIAL_WRITE_BIT) |
                                 VMA_ALLOCATION_CREATE_MAPPED_BIT;

            const VkBufferCreateInfo bufferInfo = vk::bufferCreateInfo( isCopySource ? VK_BUFFER_USAGE_TRANSFER_DST_BIT : VK_BUFFER_USAGE_TRANSFER_SRC_BIT, size );
            LockGuard<Mutex> w_lock( VK_API::GetStateTracker()._allocatorInstance._allocatorLock );
            VK_CHECK( vmaCreateBuffer( *VK_API::GetStateTracker()._allocatorInstance._allocator,
                                       &bufferInfo,
                                       &vmaallocInfo,
                                       &ret->_buffer,
                                       &ret->_allocation,
                                       &ret->_allocInfo ) );

            Str<160> stagingName;
            Util::StringFormatTo( stagingName, "{}_staging_buffer", bufferName.data() );
            Debug::SetObjectName( VK_API::GetStateTracker()._device->getVKDevice(), (uint64_t)ret->_buffer, VK_OBJECT_TYPE_BUFFER, stagingName.c_str() );
            g_bufferCount.fetch_add(1u);
            return ret;
        }
    } //namespace VKUtil
}; //namespace Divide
