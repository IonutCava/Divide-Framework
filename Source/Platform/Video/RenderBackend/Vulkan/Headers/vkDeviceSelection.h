// Copyright (c) 2026 DIVIDE-Studio

#pragma once

#include "Platform/Video/Headers/GPUAdapter.h"

#include <vulkan/vulkan_core.h>

namespace Divide::VKUtil
{
    [[nodiscard]] constexpr GPUAdapterType ToGPUAdapterType( const VkPhysicalDeviceType type ) noexcept
    {
        switch ( type )
        {
            case VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU:   return GPUAdapterType::DISCRETE;
            case VK_PHYSICAL_DEVICE_TYPE_INTEGRATED_GPU: return GPUAdapterType::INTEGRATED;
            case VK_PHYSICAL_DEVICE_TYPE_VIRTUAL_GPU:    return GPUAdapterType::VIRTUAL;
            case VK_PHYSICAL_DEVICE_TYPE_CPU:            return GPUAdapterType::CPU;
            default:                                     return GPUAdapterType::OTHER;
        }
    }

    [[nodiscard]] constexpr U64 DeviceLocalMemoryBytes( const VkPhysicalDeviceMemoryProperties& memory ) noexcept
    {
        U64 bytes = 0u;
        for ( U32 i = 0u; i < memory.memoryHeapCount && i < VK_MAX_MEMORY_HEAPS; ++i )
        {
            if ( ( memory.memoryHeaps[i].flags & VK_MEMORY_HEAP_DEVICE_LOCAL_BIT ) != 0u )
            {
                bytes += memory.memoryHeaps[i].size;
            }
        }
        return bytes;
    }

    /// Compares every VkBool32 member of a Vulkan feature struct. Extensible structs (VkPhysicalDeviceVulkan1xFeatures)
    /// start their feature bits after the sType/pNext header; VkPhysicalDeviceFeatures has no header.
    template<typename Features>
    [[nodiscard]] constexpr size_t FirstFeatureOffset() noexcept
    {
        if constexpr ( std::is_same_v<Features, VkPhysicalDeviceFeatures> )
        {
            return 0u;
        }
        else
        {
            return offsetof( Features, pNext ) + sizeof( void* );
        }
    }

    template<typename Features>
    [[nodiscard]] bool HasRequiredFeatures( const Features& required, const Features& available ) noexcept
    {
        constexpr size_t firstFeature = FirstFeatureOffset<Features>();
        constexpr size_t featureCount = ( sizeof( Features ) - firstFeature ) / sizeof( VkBool32 );

        const U8* requiredBytes = reinterpret_cast<const U8*>( &required ) + firstFeature;
        const U8* availableBytes = reinterpret_cast<const U8*>( &available ) + firstFeature;
        for ( size_t i = 0u; i < featureCount; ++i )
        {
            VkBool32 requiredBit = VK_FALSE;
            VkBool32 availableBit = VK_FALSE;
            std::memcpy( &requiredBit, requiredBytes + i * sizeof( VkBool32 ), sizeof( VkBool32 ) );
            std::memcpy( &availableBit, availableBytes + i * sizeof( VkBool32 ), sizeof( VkBool32 ) );
            if ( requiredBit == VK_TRUE && availableBit != VK_TRUE )
            {
                return false;
            }
        }
        return true;
    }

    /// Runs a Vulkan count-then-fetch enumeration, retrying while it returns VK_INCOMPLETE.
    /// Returns VK_SUCCESS with the complete list, or the failing result (VK_INCOMPLETE once maxAttempts run out) with 'out' cleared.
    template<typename Element, typename Enumerate>
    [[nodiscard]] VkResult EnumerateComplete( Enumerate&& enumerate, vector<Element>& out, const U8 maxAttempts )
    {
        VkResult result = VK_INCOMPLETE;
        for ( U8 attempt = 0u; attempt < maxAttempts && result == VK_INCOMPLETE; ++attempt )
        {
            U32 count = 0u;
            result = enumerate( &count, nullptr );
            if ( result != VK_SUCCESS )
            {
                break;
            }
            if ( count == 0u )
            {
                // A null data pointer would turn the fetch into another count query that writes no handles
                out.clear();
                return VK_SUCCESS;
            }
            out.resize( count );
            result = enumerate( &count, out.data() );
            out.resize( count );
        }
        if ( result != VK_SUCCESS )
        {
            out.clear();
        }
        return result;
    }

    // Avoid reserving another full-size image in shared memory. Keep the extra
    // buffering for refresh-paced modes, including the fallback when VSync is off.
    template<typename Enumerate>
    [[nodiscard]] bool PreferDoubleBuffering( const VkPhysicalDeviceType deviceType, const VkPresentModeKHR requestedMode,
                                               Enumerate&& enumerateModes )
    {
        if ( deviceType != VK_PHYSICAL_DEVICE_TYPE_INTEGRATED_GPU || requestedMode != VK_PRESENT_MODE_IMMEDIATE_KHR )
        {
            return false;
        }

        vector<VkPresentModeKHR> modes;
        return EnumerateComplete( enumerateModes, modes, Config::Vulkan::PHYSICAL_DEVICE_ENUMERATION_ATTEMPTS ) == VK_SUCCESS &&
               std::ranges::find( modes, requestedMode ) != modes.end();
    }
}
