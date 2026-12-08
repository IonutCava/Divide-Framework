// Copyright (c) 2026 DIVIDE-Studio

#pragma once

#include <vulkan/vulkan_core.h>

namespace Divide::VKUtil
{
    struct PhysicalDeviceCandidate
    {
        U64 _deviceLocalBytes{ 0u };
        VkPhysicalDeviceType _type{ VK_PHYSICAL_DEVICE_TYPE_OTHER };
        U32 _apiVersion{ 0u };
    };

    inline constexpr size_t INVALID_PHYSICAL_DEVICE_INDEX = SIZE_MAX;

    [[nodiscard]] constexpr U8 PhysicalDeviceTypeRank( const VkPhysicalDeviceType type ) noexcept
    {
        switch ( type )
        {
            case VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU:   return 4u;
            case VK_PHYSICAL_DEVICE_TYPE_INTEGRATED_GPU: return 3u;
            case VK_PHYSICAL_DEVICE_TYPE_VIRTUAL_GPU:    return 2u;
            case VK_PHYSICAL_DEVICE_TYPE_CPU:            return 1u;
            default:                                     return 0u;
        }
    }

    [[nodiscard]] constexpr const char* PhysicalDeviceTypeName( const VkPhysicalDeviceType type ) noexcept
    {
        switch ( type )
        {
            case VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU:   return "discrete";
            case VK_PHYSICAL_DEVICE_TYPE_INTEGRATED_GPU: return "integrated";
            case VK_PHYSICAL_DEVICE_TYPE_VIRTUAL_GPU:    return "virtual";
            case VK_PHYSICAL_DEVICE_TYPE_CPU:            return "cpu";
            default:                                     return "other";
        }
    }

    /// Picks among devices that already meet every engine requirement: the best device type wins
    /// (discrete, integrated, virtual, CPU, other), then the most device-local memory, then the newest
    /// Vulkan API version (two installed drivers can expose the same GPU), then enumeration order.
    [[nodiscard]] constexpr size_t PickPhysicalDevice( const std::span<const PhysicalDeviceCandidate> candidates ) noexcept
    {
        size_t best = INVALID_PHYSICAL_DEVICE_INDEX;
        for ( size_t i = 0u; i < candidates.size(); ++i )
        {
            if ( best == INVALID_PHYSICAL_DEVICE_INDEX )
            {
                best = i;
                continue;
            }

            const PhysicalDeviceCandidate& candidate = candidates[i];
            const PhysicalDeviceCandidate& current = candidates[best];
            const U8 candidateRank = PhysicalDeviceTypeRank( candidate._type );
            const U8 currentRank = PhysicalDeviceTypeRank( current._type );
            if ( candidateRank != currentRank )
            {
                if ( candidateRank > currentRank )
                {
                    best = i;
                }
            }
            else if ( candidate._deviceLocalBytes != current._deviceLocalBytes )
            {
                if ( candidate._deviceLocalBytes > current._deviceLocalBytes )
                {
                    best = i;
                }
            }
            else if ( candidate._apiVersion > current._apiVersion )
            {
                best = i;
            }
        }
        return best;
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
}
