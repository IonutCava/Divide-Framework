// Copyright (c) 2026 DIVIDE-Studio
#include "UnitTests/unitTestCommon.h"

#include "Core/Headers/Configuration.h"
#include "Platform/Video/Headers/GFXDevice.h"
#include "Platform/Video/RenderBackend/Vulkan/Headers/vkDeviceSelection.h"

namespace Divide
{
    namespace
    {
        constexpr U64 GiB = 1024ull * 1024ull * 1024ull;

        [[nodiscard]] GPUAdapterInfo MakeAdapter( const char* name, const char* uuid, const GPUAdapterType type, const U64 deviceLocalBytes,
                                                  const U32 apiVersion = VK_MAKE_API_VERSION( 0, 1, 4, 0 ),
                                                  const GPUAdapterSupport support = GPUAdapterSupport::SUPPORTED )
        {
            GPUAdapterInfo adapter{};
            adapter._name = name;
            adapter._deviceLocalBytes = deviceLocalBytes;
            std::snprintf( adapter._uuid.data(), adapter._uuid.size(), "%s", uuid );
            adapter._apiVersion = apiVersion;
            adapter._type = type;
            adapter._support = support;
            return adapter;
        }

        [[nodiscard]] GPUAdapterChoice Pick( const vector<GPUAdapterInfo>& adapters, const std::string_view uuid = {}, const std::string_view name = {} )
        {
            return PickGPUAdapter( std::span<const GPUAdapterInfo>{ adapters.data(), adapters.size() }, uuid, name );
        }

        constexpr const char* DISCRETE_UUID = "00000000030000000000000000000000";
        constexpr const char* INTEGRATED_UUID = "00000000750000000000000000000000";
    }

    TEST_CASE( "Automatic GPU choice prefers discrete GPUs, then device-local memory, then API version, then enumeration order", "[gpu_selection]" )
    {
        CHECK( Pick( {} )._index == INVALID_GPU_ADAPTER_INDEX );
        CHECK( Pick( {} )._outcome == GPUPreferenceOutcome::AUTOMATIC );

        SECTION( "A lone supported GPU is chosen whatever its type" )
        {
            CHECK( Pick( { MakeAdapter( "iGPU", INTEGRATED_UUID, GPUAdapterType::INTEGRATED, 2u * GiB ) } )._index == 0u );
            CHECK( Pick( { MakeAdapter( "llvmpipe", "1", GPUAdapterType::CPU, 0u ) } )._index == 0u );
        }

        SECTION( "A discrete GPU beats an integrated GPU enumerated first, even with less device-local memory" )
        {
            const vector<GPUAdapterInfo> adapters{
                MakeAdapter( "iGPU", INTEGRATED_UUID, GPUAdapterType::INTEGRATED, 32u * GiB ),
                MakeAdapter( "dGPU", DISCRETE_UUID, GPUAdapterType::DISCRETE, 16u * GiB ),
            };
            CHECK( Pick( adapters )._index == 1u );
        }

        SECTION( "Device type order is discrete, integrated, virtual, CPU, other" )
        {
            vector<GPUAdapterInfo> adapters{
                MakeAdapter( "other", "1", GPUAdapterType::OTHER, 64u * GiB ),
                MakeAdapter( "cpu", "2", GPUAdapterType::CPU, 64u * GiB ),
                MakeAdapter( "virtual", "3", GPUAdapterType::VIRTUAL, 64u * GiB ),
                MakeAdapter( "integrated", "4", GPUAdapterType::INTEGRATED, 1u * GiB ),
                MakeAdapter( "discrete", "5", GPUAdapterType::DISCRETE, 1u * GiB ),
            };
            for ( size_t expected = adapters.size(); expected > 0u; --expected )
            {
                CAPTURE( expected );
                CHECK( Pick( adapters )._index == expected - 1u );
                adapters.pop_back();
            }
        }

        SECTION( "Unsupported GPUs are never chosen" )
        {
            const vector<GPUAdapterInfo> adapters{
                MakeAdapter( "dGPU", DISCRETE_UUID, GPUAdapterType::DISCRETE, 16u * GiB, VK_MAKE_API_VERSION( 0, 1, 3, 0 ), GPUAdapterSupport::API_VERSION ),
                MakeAdapter( "iGPU", INTEGRATED_UUID, GPUAdapterType::INTEGRATED, 1u * GiB ),
            };
            CHECK( Pick( adapters )._index == 1u );

            const vector<GPUAdapterInfo> none{ adapters[0] };
            CHECK( Pick( none )._index == INVALID_GPU_ADAPTER_INDEX );
        }

        SECTION( "Two drivers exposing the same GPU resolve to the newer API version; memory outranks the version" )
        {
            const vector<GPUAdapterInfo> duplicates{
                MakeAdapter( "dGPU old", DISCRETE_UUID, GPUAdapterType::DISCRETE, 16u * GiB, VK_MAKE_API_VERSION( 0, 1, 4, 302 ) ),
                MakeAdapter( "dGPU new", DISCRETE_UUID, GPUAdapterType::DISCRETE, 16u * GiB, VK_MAKE_API_VERSION( 0, 1, 4, 359 ) ),
            };
            CHECK( Pick( duplicates )._index == 1u );

            const vector<GPUAdapterInfo> memoryFirst{
                MakeAdapter( "small", "1", GPUAdapterType::DISCRETE, 8u * GiB, VK_MAKE_API_VERSION( 0, 1, 4, 400 ) ),
                MakeAdapter( "large", "2", GPUAdapterType::DISCRETE, 16u * GiB, VK_MAKE_API_VERSION( 0, 1, 4, 0 ) ),
            };
            CHECK( Pick( memoryFirst )._index == 1u );
        }

        SECTION( "Identical GPUs keep enumeration order" )
        {
            const vector<GPUAdapterInfo> adapters{
                MakeAdapter( "twin", "1", GPUAdapterType::DISCRETE, 16u * GiB ),
                MakeAdapter( "twin", "2", GPUAdapterType::DISCRETE, 16u * GiB ),
            };
            CHECK( Pick( adapters )._index == 0u );
        }
    }

    TEST_CASE( "A saved GPU choice resolves by UUID, then by name, and falls back to the automatic choice", "[gpu_selection]" )
    {
        const vector<GPUAdapterInfo> adapters{
            MakeAdapter( "AMD Radeon RX 9070 XT", DISCRETE_UUID, GPUAdapterType::DISCRETE, 16u * GiB ),
            MakeAdapter( "AMD Radeon(TM) Graphics", INTEGRATED_UUID, GPUAdapterType::INTEGRATED, GiB / 2u ),
            MakeAdapter( "Old GPU", "11111111111111111111111111111111", GPUAdapterType::DISCRETE, 4u * GiB,
                         VK_MAKE_API_VERSION( 0, 1, 3, 0 ), GPUAdapterSupport::API_VERSION ),
        };

        SECTION( "Nothing saved" )
        {
            const GPUAdapterChoice choice = Pick( adapters );
            CHECK( choice._index == 0u );
            CHECK( choice._outcome == GPUPreferenceOutcome::AUTOMATIC );
            CHECK( GPUPreferenceHonoured( choice._outcome ) );
        }

        SECTION( "UUID match, case-insensitive, even when the saved name is stale" )
        {
            const GPUAdapterChoice choice = Pick( adapters, INTEGRATED_UUID, "Renamed by a driver update" );
            CHECK( choice._index == 1u );
            CHECK( choice._outcome == GPUPreferenceOutcome::MATCHED_UUID );

            CHECK( Pick( adapters, "000000007500000000000000000000AB" )._outcome == GPUPreferenceOutcome::NOT_FOUND );
            const vector<GPUAdapterInfo> upper{ MakeAdapter( "x", "ABCDEF00000000000000000000000000", GPUAdapterType::DISCRETE, GiB ) };
            CHECK( Pick( upper, "abcdef00000000000000000000000000" )._outcome == GPUPreferenceOutcome::MATCHED_UUID );
        }

        SECTION( "Name fallback when the UUID changed" )
        {
            const GPUAdapterChoice choice = Pick( adapters, "22222222222222222222222222222222", "AMD Radeon(TM) Graphics" );
            CHECK( choice._index == 1u );
            CHECK( choice._outcome == GPUPreferenceOutcome::MATCHED_NAME );

            CHECK( Pick( adapters, {}, "AMD Radeon(TM) Graphics" )._outcome == GPUPreferenceOutcome::MATCHED_NAME );
            CHECK( Pick( adapters, {}, "amd radeon(tm) graphics" )._outcome == GPUPreferenceOutcome::NOT_FOUND );
        }

        SECTION( "Name fallback with identical GPUs picks the best-ranked one" )
        {
            const vector<GPUAdapterInfo> twins{
                MakeAdapter( "Twin", "1", GPUAdapterType::DISCRETE, 8u * GiB ),
                MakeAdapter( "Twin", "2", GPUAdapterType::DISCRETE, 16u * GiB ),
            };
            const GPUAdapterChoice choice = Pick( twins, "3", "Twin" );
            CHECK( choice._index == 1u );
            CHECK( choice._outcome == GPUPreferenceOutcome::MATCHED_NAME );
        }

        SECTION( "A saved GPU that is present but unsupported falls back" )
        {
            const GPUAdapterChoice byUUID = Pick( adapters, "11111111111111111111111111111111" );
            CHECK( byUUID._index == 0u );
            CHECK( byUUID._outcome == GPUPreferenceOutcome::UNSUPPORTED );
            CHECK_FALSE( GPUPreferenceHonoured( byUUID._outcome ) );

            CHECK( Pick( adapters, {}, "Old GPU" )._outcome == GPUPreferenceOutcome::UNSUPPORTED );
        }

        SECTION( "A saved GPU that is gone falls back" )
        {
            const GPUAdapterChoice choice = Pick( adapters, "33333333333333333333333333333333", "Removed GPU" );
            CHECK( choice._index == 0u );
            CHECK( choice._outcome == GPUPreferenceOutcome::NOT_FOUND );
            CHECK_FALSE( GPUPreferenceHonoured( choice._outcome ) );
        }

        SECTION( "Every outcome has a name and an honoured verdict" )
        {
            for ( U8 i = 0u; i < to_base( GPUPreferenceOutcome::COUNT ); ++i )
            {
                const GPUPreferenceOutcome outcome = static_cast<GPUPreferenceOutcome>( i );
                CAPTURE( i );
                CHECK( std::string_view{ Names::gpuPreferenceOutcome[i] } != "UNKNOWN" );
                CHECK( GPUPreferenceHonoured( outcome ) == ( outcome != GPUPreferenceOutcome::UNSUPPORTED && outcome != GPUPreferenceOutcome::NOT_FOUND ) );
            }
        }
    }

    TEST_CASE( "Saving a GPU choice writes both config fields and refuses unsupported GPUs", "[gpu_selection]" )
    {
        Configuration config{};
        config.changed( false );

        const GPUAdapterInfo discrete = MakeAdapter( "AMD Radeon RX 9070 XT", DISCRETE_UUID, GPUAdapterType::DISCRETE, 16u * GiB );
        GFXDevice::SetPreferredGPU( config, &discrete );
        CHECK( config.runtime.preferredGPU == DISCRETE_UUID );
        CHECK( config.runtime.preferredGPUName == "AMD Radeon RX 9070 XT" );
        CHECK( config.changed() );

        config.changed( false );
        GFXDevice::SetPreferredGPU( config, &discrete );
        CHECK_FALSE( config.changed() );

        const GPUAdapterInfo unsupported = MakeAdapter( "Old GPU", "1", GPUAdapterType::DISCRETE, GiB, VK_MAKE_API_VERSION( 0, 1, 3, 0 ), GPUAdapterSupport::API_VERSION );
        GFXDevice::SetPreferredGPU( config, &unsupported );
        CHECK( config.runtime.preferredGPU == DISCRETE_UUID );
        CHECK_FALSE( config.changed() );

        GFXDevice::SetPreferredGPU( config, nullptr );
        CHECK( config.runtime.preferredGPU.empty() );
        CHECK( config.runtime.preferredGPUName.empty() );
        CHECK( config.changed() );
    }

    TEST_CASE( "Vulkan conserves shared swapchain memory only for available immediate presentation", "[gpu_selection][vulkan][render_smoke]" )
    {
        constexpr auto integrated = VK_PHYSICAL_DEVICE_TYPE_INTEGRATED_GPU;
        constexpr auto immediate = VK_PRESENT_MODE_IMMEDIATE_KHR;
        constexpr auto fifo = VK_PRESENT_MODE_FIFO_KHR;
        const auto available = []( U32* count, VkPresentModeKHR* modes )
        {
            *count = 2u;
            if ( modes != nullptr )
            {
                modes[0] = VK_PRESENT_MODE_FIFO_KHR;
                modes[1] = VK_PRESENT_MODE_IMMEDIATE_KHR;
            }
            return VK_SUCCESS;
        };

        CHECK_FALSE( VKUtil::PreferDoubleBuffering( VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU, immediate, available ) );
        CHECK_FALSE( VKUtil::PreferDoubleBuffering( integrated, fifo, available ) );
        CHECK_FALSE( VKUtil::PreferDoubleBuffering( integrated, VK_PRESENT_MODE_FIFO_RELAXED_KHR, available ) );
        CHECK( VKUtil::PreferDoubleBuffering( integrated, immediate, available ) );
        CHECK_FALSE( VKUtil::PreferDoubleBuffering( integrated, immediate, []( U32* count, VkPresentModeKHR* modes )
        {
            *count = 1u;
            if ( modes != nullptr )
            {
                modes[0] = VK_PRESENT_MODE_FIFO_KHR;
            }
            return VK_SUCCESS;
        } ) );
        CHECK_FALSE( VKUtil::PreferDoubleBuffering( integrated, immediate, []( U32*, VkPresentModeKHR* )
        {
            return VK_ERROR_SURFACE_LOST_KHR;
        } ) );
    }

    TEST_CASE( "Vulkan device types map to every GPU adapter type", "[gpu_selection][vulkan]" )
    {
        CHECK( VKUtil::ToGPUAdapterType( VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU ) == GPUAdapterType::DISCRETE );
        CHECK( VKUtil::ToGPUAdapterType( VK_PHYSICAL_DEVICE_TYPE_INTEGRATED_GPU ) == GPUAdapterType::INTEGRATED );
        CHECK( VKUtil::ToGPUAdapterType( VK_PHYSICAL_DEVICE_TYPE_VIRTUAL_GPU ) == GPUAdapterType::VIRTUAL );
        CHECK( VKUtil::ToGPUAdapterType( VK_PHYSICAL_DEVICE_TYPE_CPU ) == GPUAdapterType::CPU );
        CHECK( VKUtil::ToGPUAdapterType( VK_PHYSICAL_DEVICE_TYPE_OTHER ) == GPUAdapterType::OTHER );

        for ( U8 i = 0u; i < to_base( GPUAdapterType::COUNT ); ++i )
        {
            for ( U8 j = i + 1u; j < to_base( GPUAdapterType::COUNT ); ++j )
            {
                CAPTURE( i, j );
                CHECK( GPUAdapterTypeRank( static_cast<GPUAdapterType>( i ) ) != GPUAdapterTypeRank( static_cast<GPUAdapterType>( j ) ) );
            }
        }
        for ( U8 i = 0u; i < to_base( GPUAdapterSupport::COUNT ); ++i )
        {
            CHECK( std::string_view{ Names::gpuAdapterSupport[i] } != "UNKNOWN" );
        }
    }

    TEST_CASE( "Vulkan device-local memory counts only device-local heaps", "[gpu_selection][vulkan]" )
    {
        VkPhysicalDeviceMemoryProperties memory{};
        CHECK( VKUtil::DeviceLocalMemoryBytes( memory ) == 0u );

        memory.memoryHeapCount = 3u;
        memory.memoryHeaps[0] = { 16u * GiB, VK_MEMORY_HEAP_DEVICE_LOCAL_BIT };
        memory.memoryHeaps[1] = { 32u * GiB, 0u };
        memory.memoryHeaps[2] = { 256u * 1024u * 1024u, VK_MEMORY_HEAP_DEVICE_LOCAL_BIT };
        CHECK( VKUtil::DeviceLocalMemoryBytes( memory ) == 16u * GiB + 256u * 1024u * 1024u );

        memory.memoryHeapCount = VK_MAX_MEMORY_HEAPS + 1u;
        CHECK( VKUtil::DeviceLocalMemoryBytes( memory ) == 16u * GiB + 256u * 1024u * 1024u );
    }

    TEST_CASE( "Vulkan required-feature checks compare every feature bit and ignore struct headers", "[gpu_selection][vulkan]" )
    {
        VkPhysicalDeviceFeatures required10{};
        VkPhysicalDeviceFeatures available10{};
        CHECK( VKUtil::HasRequiredFeatures( required10, available10 ) );
        required10.shaderCullDistance = VK_TRUE;
        CHECK_FALSE( VKUtil::HasRequiredFeatures( required10, available10 ) );
        available10.shaderCullDistance = VK_TRUE;
        CHECK( VKUtil::HasRequiredFeatures( required10, available10 ) );
        required10.robustBufferAccess = VK_TRUE;
        CHECK_FALSE( VKUtil::HasRequiredFeatures( required10, available10 ) );

        VkPhysicalDeviceVulkan14Features required14{};
        required14.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_4_FEATURES;
        VkPhysicalDeviceVulkan14Features available14{};
        available14.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_4_FEATURES;
        available14.pNext = &available10;
        CHECK( VKUtil::HasRequiredFeatures( required14, available14 ) );

        required14.pushDescriptor = VK_TRUE;
        CHECK_FALSE( VKUtil::HasRequiredFeatures( required14, available14 ) );
        available14.pushDescriptor = VK_TRUE;
        CHECK( VKUtil::HasRequiredFeatures( required14, available14 ) );

        required14.globalPriorityQuery = VK_TRUE;
        CHECK_FALSE( VKUtil::HasRequiredFeatures( required14, available14 ) );

        VkPhysicalDeviceVulkan12Features required12{};
        VkPhysicalDeviceVulkan12Features available12{};
        required12.vulkanMemoryModelAvailabilityVisibilityChains = VK_TRUE;
        CHECK_FALSE( VKUtil::HasRequiredFeatures( required12, available12 ) );
    }
    TEST_CASE( "Vulkan enumeration retries incomplete results a bounded number of times and reports failures", "[gpu_selection][vulkan]" )
    {
        constexpr U8 MAX_ATTEMPTS = 4u;

        SECTION( "A stable list is fetched in one attempt" )
        {
            U32 calls = 0u;
            vector<U32> out;
            const VkResult result = VKUtil::EnumerateComplete( [&calls]( U32* count, U32* items )
            {
                ++calls;
                if ( items == nullptr )
                {
                    *count = 2u;
                    return VK_SUCCESS;
                }
                items[0] = 10u;
                items[1] = 20u;
                *count = 2u;
                return VK_SUCCESS;
            }, out, MAX_ATTEMPTS );

            CHECK( result == VK_SUCCESS );
            CHECK( calls == 2u );
            REQUIRE( out.size() == 2u );
            CHECK( out[0] == 10u );
            CHECK( out[1] == 20u );
        }

        SECTION( "An adapter that appears between the count and fetch is picked up on the next attempt" )
        {
            U32 available = 1u;
            U32 fetches = 0u;
            vector<U32> out;
            const VkResult result = VKUtil::EnumerateComplete( [&available, &fetches]( U32* count, U32* items )
            {
                if ( items == nullptr )
                {
                    *count = available;
                    return VK_SUCCESS;
                }
                ++fetches;
                available = 2u;
                const bool truncated = *count < available;
                *count = std::min( *count, available );
                for ( U32 i = 0u; i < *count; ++i )
                {
                    items[i] = i;
                }
                return truncated ? VK_INCOMPLETE : VK_SUCCESS;
            }, out, MAX_ATTEMPTS );

            CHECK( fetches == 2u );
            CHECK( result == VK_SUCCESS );
            CHECK( out.size() == 2u );
        }

        SECTION( "An empty first count returns an empty list without a fetch, even if an adapter appears right after" )
        {
            U32 available = 0u;
            U32 fetches = 0u;
            vector<U32> out;
            const VkResult result = VKUtil::EnumerateComplete( [&available, &fetches]( U32* count, U32* items )
            {
                if ( items == nullptr )
                {
                    *count = available;
                    available = 1u;
                    return VK_SUCCESS;
                }
                ++fetches;
                return VK_SUCCESS;
            }, out, MAX_ATTEMPTS );

            CHECK( result == VK_SUCCESS );
            CHECK( fetches == 0u );
            CHECK( out.empty() );
        }

        SECTION( "Endless VK_INCOMPLETE gives up after the attempt limit with an empty list" )
        {
            U32 fetches = 0u;
            vector<U32> out;
            const VkResult result = VKUtil::EnumerateComplete( [&fetches]( U32* count, U32* items )
            {
                if ( items == nullptr )
                {
                    *count = 1u;
                    return VK_SUCCESS;
                }
                ++fetches;
                items[0] = 1u;
                return VK_INCOMPLETE;
            }, out, MAX_ATTEMPTS );

            CHECK( result == VK_INCOMPLETE );
            CHECK( fetches == MAX_ATTEMPTS );
            CHECK( out.empty() );
        }

        SECTION( "An error from either query is returned with an empty list" )
        {
            const bool failCount = GENERATE( true, false );
            CAPTURE( failCount );
            vector<U32> out{ 7u };
            const VkResult result = VKUtil::EnumerateComplete( [failCount]( U32* count, U32* items )
            {
                if ( items == nullptr )
                {
                    *count = 1u;
                    return failCount ? VK_ERROR_INITIALIZATION_FAILED : VK_SUCCESS;
                }
                return VK_ERROR_OUT_OF_HOST_MEMORY;
            }, out, MAX_ATTEMPTS );

            CHECK( result == ( failCount ? VK_ERROR_INITIALIZATION_FAILED : VK_ERROR_OUT_OF_HOST_MEMORY ) );
            CHECK( out.empty() );
        }
    }
}
