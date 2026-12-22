// Copyright (c) 2026 DIVIDE-Studio

#include "Headers/vkDevice.h"
#include "Headers/VKWrapper.h"
#include "Headers/vkDeviceSelection.h"

#include "Core/Headers/RenderSmokeTest.h"
#include "Utility/Headers/Localization.h"

#include <cinttypes>

namespace Divide
{
    thread_local VKDevice::SmokeFailureState VKDevice::s_smokeFailureState{};

    namespace
    {
        constexpr const char* REQUIRED_DEVICE_EXTENSIONS[] = {
            VK_EXT_CUSTOM_BORDER_COLOR_EXTENSION_NAME,
            VK_EXT_DESCRIPTOR_BUFFER_EXTENSION_NAME,
            VK_KHR_PUSH_DESCRIPTOR_EXTENSION_NAME //< Core in VK 1.4 but throws validation errors if missing
        };

        struct RequiredFeatures
        {
            VkPhysicalDeviceVulkan14Features _vk14{};
            VkPhysicalDeviceVulkan13Features _vk13{};
            VkPhysicalDeviceVulkan12Features _vk12{};
            VkPhysicalDeviceVulkan11Features _vk11{};
            VkPhysicalDeviceFeatures _vk10{};
        };

        [[nodiscard]] GPUAdapterInfo DescribePhysicalDevice( const VkPhysicalDevice device )
        {
            VkPhysicalDeviceIDProperties identity{};
            identity.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_ID_PROPERTIES;
            VkPhysicalDeviceProperties2 properties{};
            properties.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2;
            properties.pNext = &identity;
            vkGetPhysicalDeviceProperties2( device, &properties );

            VkPhysicalDeviceMemoryProperties memory{};
            vkGetPhysicalDeviceMemoryProperties( device, &memory );

            GPUAdapterInfo info{};
            info._name = properties.properties.deviceName;
            info._deviceLocalBytes = VKUtil::DeviceLocalMemoryBytes( memory );
            info._apiVersion = properties.properties.apiVersion;
            info._type = VKUtil::ToGPUAdapterType( properties.properties.deviceType );
            for ( size_t i = 0u; i < VK_UUID_SIZE; ++i )
            {
                std::snprintf( info._uuid.data() + i * 2u, 3u, "%02x", to_U32( identity.deviceUUID[i] ) );
            }
            return info;
        }

        /// True if the device's own timestamps can be read together with the CPU clock
        [[nodiscard]] bool SupportsDeviceTimeDomain( const VkInstance instance, const VkPhysicalDevice device )
        {
            const auto getTimeDomains = reinterpret_cast<PFN_vkGetPhysicalDeviceCalibrateableTimeDomainsKHR>(
                vkGetInstanceProcAddr( instance, "vkGetPhysicalDeviceCalibrateableTimeDomainsKHR" ) );
            if ( getTimeDomains == nullptr )
            {
                return false;
            }

            U32 domainCount = 0u;
            if ( getTimeDomains( device, &domainCount, nullptr ) != VK_SUCCESS )
            {
                return false;
            }
            vector<VkTimeDomainKHR> domains( domainCount );
            return getTimeDomains( device, &domainCount, domains.data() ) == VK_SUCCESS &&
                   std::ranges::find( domains, VK_TIME_DOMAIN_DEVICE_KHR ) != domains.end();
        }

        /// Names the first requirement an adapter rejected by vk-bootstrap fails. Display only: support itself comes from vk-bootstrap.
        void DescribeUnsupportedAdapter( const VkPhysicalDevice device, const VkSurfaceKHR surface, const RequiredFeatures& required, GPUAdapterInfo& info )
        {
            if ( VK_API_VERSION_MAJOR( info._apiVersion ) == 1u && VK_API_VERSION_MINOR( info._apiVersion ) < Config::MINIMUM_VULKAN_MINOR_VERSION )
            {
                info._support = GPUAdapterSupport::API_VERSION;
                info._supportDetail = Util::StringFormat( "{}.{}.{} < 1.{}",
                                                          VK_API_VERSION_MAJOR( info._apiVersion ),
                                                          VK_API_VERSION_MINOR( info._apiVersion ),
                                                          VK_API_VERSION_PATCH( info._apiVersion ),
                                                          Config::MINIMUM_VULKAN_MINOR_VERSION );
                return;
            }

            U32 extensionCount = 0u;
            vkEnumerateDeviceExtensionProperties( device, nullptr, &extensionCount, nullptr );
            vector<VkExtensionProperties> extensions( extensionCount );
            vkEnumerateDeviceExtensionProperties( device, nullptr, &extensionCount, extensions.data() );
            for ( const char* requiredExtension : REQUIRED_DEVICE_EXTENSIONS )
            {
                const bool present = eastl::any_of( extensions.cbegin(), extensions.cend(), [requiredExtension]( const VkExtensionProperties& extension )
                {
                    return std::strcmp( extension.extensionName, requiredExtension ) == 0;
                } );
                if ( !present )
                {
                    info._support = GPUAdapterSupport::MISSING_EXTENSION;
                    info._supportDetail = requiredExtension;
                    return;
                }
            }

            RequiredFeatures available{};
            available._vk14.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_4_FEATURES;
            available._vk13.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES;
            available._vk13.pNext = &available._vk14;
            available._vk12.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES;
            available._vk12.pNext = &available._vk13;
            available._vk11.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_1_FEATURES;
            available._vk11.pNext = &available._vk12;
            VkPhysicalDeviceFeatures2 features{};
            features.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2;
            features.pNext = &available._vk11;
            vkGetPhysicalDeviceFeatures2( device, &features );
            available._vk10 = features.features;

            const char* missingFeatures = !VKUtil::HasRequiredFeatures( required._vk10, available._vk10 ) ? "Vulkan 1.0"
                                        : !VKUtil::HasRequiredFeatures( required._vk11, available._vk11 ) ? "Vulkan 1.1"
                                        : !VKUtil::HasRequiredFeatures( required._vk12, available._vk12 ) ? "Vulkan 1.2"
                                        : !VKUtil::HasRequiredFeatures( required._vk13, available._vk13 ) ? "Vulkan 1.3"
                                        : !VKUtil::HasRequiredFeatures( required._vk14, available._vk14 ) ? "Vulkan 1.4"
                                        : nullptr;
            if ( missingFeatures != nullptr )
            {
                info._support = GPUAdapterSupport::MISSING_FEATURES;
                info._supportDetail = missingFeatures;
                return;
            }

            U32 familyCount = 0u;
            vkGetPhysicalDeviceQueueFamilyProperties( device, &familyCount, nullptr );
            bool canPresent = false;
            for ( U32 family = 0u; family < familyCount && !canPresent; ++family )
            {
                VkBool32 supported = VK_FALSE;
                canPresent = vkGetPhysicalDeviceSurfaceSupportKHR( device, family, surface, &supported ) == VK_SUCCESS && supported == VK_TRUE;
            }
            info._support = canPresent ? GPUAdapterSupport::OTHER_REQUIREMENT : GPUAdapterSupport::NO_PRESENTATION;
        }

        [[nodiscard]] string DescribeAPIVersion( const U32 apiVersion )
        {
            return Util::StringFormat( "{}.{}.{}", VK_API_VERSION_MAJOR( apiVersion ), VK_API_VERSION_MINOR( apiVersion ), VK_API_VERSION_PATCH( apiVersion ) );
        }

        [[noreturn]] void FinishVulkanDeviceLost( std::FILE* output, const char* operation, const VKDevice* device ) noexcept
        {
            VKDevice::SetPendingSmokeDeviceLossFailure( output );
            if ( std::fprintf( output, "detail=%s\n", operation != nullptr ? operation : "<unknown>" ) < 0 ||
                 std::fflush( output ) != 0 )
            {
                RenderSmokeTest::EndFailure( output, RenderSmokeTest::IO_FAILURE_EXIT );
            }

            if ( device == nullptr )
            {
                device = VK_API::GetStateTracker()._device;
            }
            if ( device != nullptr )
            {
                device->writeDeviceFaultInfo( output );
            }
            else
            {
                std::fprintf( output, "device_fault=unavailable_before_device_registration\n" );
            }
            RenderSmokeTest::EndFailure( output, RenderSmokeTest::DEVICE_LOST_EXIT );
        }
    }

    [[noreturn]] void ReportVulkanDeviceLost( const char* operation, const VKDevice* device ) noexcept
    {
        FinishVulkanDeviceLost( RenderSmokeTest::BeginFailure( "device_lost" ), operation, device );
    }

    VKDevice::ScopedSmokeTimelineOp::ScopedSmokeTimelineOp() noexcept
        : _previous( s_smokeFailureState._timelineOpActive )
    {
        s_smokeFailureState._timelineOpActive = RenderSmokeTest::Enabled();
    }

    VKDevice::ScopedSmokeTimelineOp::~ScopedSmokeTimelineOp()
    {
        s_smokeFailureState._timelineOpActive = _previous;
    }

    bool VKDevice::SmokeQueueSubmitActive() noexcept
    {
        return s_smokeFailureState._queueSubmitActive;
    }

    bool VKDevice::SmokeTimelineOpActive() noexcept
    {
        return s_smokeFailureState._timelineOpActive;
    }

    std::FILE* VKDevice::PendingSmokeDeviceLossFailure() noexcept
    {
        return s_smokeFailureState._deviceLossFailure;
    }

    void VKDevice::SetPendingSmokeDeviceLossFailure( std::FILE* output ) noexcept
    {
        s_smokeFailureState._deviceLossFailure = output;
    }

    void VKDevice::finishSmokeDeviceLossCheck( const char* operation, const VkResult result ) const noexcept
    {
        std::FILE* deferredFailure = s_smokeFailureState._deviceLossFailure;
        if ( deferredFailure != nullptr )
        {
            if ( result == VK_ERROR_DEVICE_LOST )
            {
                FinishVulkanDeviceLost( deferredFailure, operation, this );
            }
            std::fprintf( deferredFailure, "deferred_result=%d\n", to_I32( result ) );
            RenderSmokeTest::EndFailure( deferredFailure, RenderSmokeTest::VALIDATION_FAILURE_EXIT );
        }
        if ( result == VK_ERROR_DEVICE_LOST && RenderSmokeTest::Enabled() )
        {
            ReportVulkanDeviceLost( operation, this );
        }
    }

    VKDevice::VKDevice( vkb::Instance& instance, VkSurfaceKHR targetSurface, const std::string_view preferredGPUUUID, const std::string_view preferredGPUName )
    {
        supportsDescriptorBuffers(true);

        VkPhysicalDeviceDescriptorBufferFeaturesEXT descriptorBufferFeatures{};
        descriptorBufferFeatures.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_DESCRIPTOR_BUFFER_FEATURES_EXT;
        descriptorBufferFeatures.descriptorBuffer = VK_TRUE;
        descriptorBufferFeatures.descriptorBufferPushDescriptors = VK_TRUE;

        VkPhysicalDeviceBufferDeviceAddressFeatures bufferDeviceAddressFeatures{};
        bufferDeviceAddressFeatures.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_BUFFER_DEVICE_ADDRESS_FEATURES;
        bufferDeviceAddressFeatures.bufferDeviceAddress = VK_TRUE;
        bufferDeviceAddressFeatures.pNext = &descriptorBufferFeatures;

        VkPhysicalDeviceVulkan14Features vk14features{};
        vk14features.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_4_FEATURES;
        vk14features.maintenance5 = VK_TRUE;
        vk14features.maintenance6 = VK_TRUE;
        vk14features.pushDescriptor = VK_TRUE;

        VkPhysicalDeviceVulkan13Features vk13features{};
        vk13features.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES;
        vk13features.synchronization2 = VK_TRUE;
        vk13features.dynamicRendering = VK_TRUE;
        vk13features.inlineUniformBlock = VK_TRUE;
        vk13features.maintenance4 = VK_TRUE;
        vk13features.shaderDemoteToHelperInvocation = VK_TRUE;
        vk13features.pNext = &bufferDeviceAddressFeatures;

        VkPhysicalDeviceVulkan12Features vk12features{};
        vk12features.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES;
        vk12features.bufferDeviceAddress = VK_TRUE;
        vk12features.samplerMirrorClampToEdge = VK_TRUE;
        vk12features.timelineSemaphore = VK_TRUE;
        vk12features.descriptorBindingPartiallyBound = VK_TRUE;
        vk12features.descriptorBindingUniformBufferUpdateAfterBind = VK_TRUE;
        vk12features.descriptorBindingSampledImageUpdateAfterBind = VK_TRUE;
        vk12features.descriptorBindingStorageImageUpdateAfterBind = VK_TRUE;
        vk12features.descriptorBindingStorageBufferUpdateAfterBind = VK_TRUE;
        vk12features.descriptorBindingUpdateUnusedWhilePending = VK_TRUE;
        vk12features.shaderSampledImageArrayNonUniformIndexing = VK_TRUE;
        vk12features.runtimeDescriptorArray = VK_TRUE;
        vk12features.descriptorBindingVariableDescriptorCount = VK_TRUE;

        VkPhysicalDeviceVulkan11Features vk11features{};
        vk11features.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_1_FEATURES;
        vk11features.shaderDrawParameters = VK_TRUE;

        VkPhysicalDeviceFeatures vk10features{};
        vk10features.independentBlend = VK_TRUE;
        vk10features.imageCubeArray = VK_TRUE;
        vk10features.geometryShader = VK_TRUE;
        vk10features.tessellationShader = VK_TRUE;
        vk10features.multiDrawIndirect = VK_TRUE;
        vk10features.drawIndirectFirstInstance = VK_TRUE;
        vk10features.depthClamp = VK_TRUE;
        vk10features.depthBiasClamp = VK_TRUE;
        vk10features.fillModeNonSolid = VK_TRUE;
        vk10features.depthBounds = VK_TRUE;
        vk10features.samplerAnisotropy = VK_TRUE;
        vk10features.sampleRateShading = VK_TRUE;
        vk10features.textureCompressionBC = VK_TRUE;
        vk10features.shaderClipDistance = VK_TRUE;
        vk10features.shaderCullDistance = VK_TRUE;

        auto selector =
                vkb::PhysicalDeviceSelector(instance)
                        .set_minimum_version( 1, Config::MINIMUM_VULKAN_MINOR_VERSION )
                        .set_surface( targetSurface )
                        .prefer_gpu_device_type( vkb::PreferredDeviceType::discrete )
                        .set_required_features( vk10features )
                        .set_required_features_11( vk11features )
                        .set_required_features_12( vk12features )
                        .set_required_features_13( vk13features )
                        .set_required_features_14( vk14features );

        for ( const char* extension : REQUIRED_DEVICE_EXTENSIONS )
        {
            selector.add_required_extension( extension );
        }

        // Enumerate before vk-bootstrap does, so every listed adapter is one vk-bootstrap also evaluated; an adapter
        // hot-plugged in between is simply not offered until the next start.
        vector<VkPhysicalDevice> physicalDevices;
        const VkResult enumerateResult = VKUtil::EnumerateComplete( [&instance]( U32* count, VkPhysicalDevice* devices )
                                                                    {
                                                                        return vkEnumeratePhysicalDevices( instance.instance, count, devices );
                                                                    },
                                                                    physicalDevices,
                                                                    Config::Vulkan::PHYSICAL_DEVICE_ENUMERATION_ATTEMPTS );
        if ( enumerateResult != VK_SUCCESS )
        {
            Console::errorfn( LOCALE_STR( "ERROR_VK_INIT" ),
                              Util::StringFormat( "vkEnumeratePhysicalDevices failed: {}", VKErrorString( enumerateResult ).c_str() ).c_str() );
            return;
        }

        vulkanMinorVersion( Config::MINIMUM_VULKAN_MINOR_VERSION );
        const vkb::Result<std::vector<vkb::PhysicalDevice>> physicalDeviceSelection = selector.select_devices();
        const std::vector<vkb::PhysicalDevice> noSuitableDevices{};
        const std::vector<vkb::PhysicalDevice>& suitableDevices = physicalDeviceSelection ? physicalDeviceSelection.value() : noSuitableDevices;

        RequiredFeatures requiredFeatures{};
        requiredFeatures._vk10 = vk10features;
        requiredFeatures._vk11 = vk11features;
        requiredFeatures._vk12 = vk12features;
        requiredFeatures._vk13 = vk13features;
        requiredFeatures._vk14 = vk14features;

        vector<size_t> suitableIndex( physicalDevices.size(), INVALID_GPU_ADAPTER_INDEX );
        _gpuSelection._adapters.resize( physicalDevices.size() );
        for ( size_t i = 0u; i < physicalDevices.size(); ++i )
        {
            GPUAdapterInfo& adapter = _gpuSelection._adapters[i];
            adapter = DescribePhysicalDevice( physicalDevices[i] );
            for ( size_t j = 0u; j < suitableDevices.size(); ++j )
            {
                if ( suitableDevices[j].physical_device == physicalDevices[i] )
                {
                    suitableIndex[i] = j;
                    adapter._support = GPUAdapterSupport::SUPPORTED;
                    break;
                }
            }
            if ( !adapter.supported() )
            {
                DescribeUnsupportedAdapter( physicalDevices[i], targetSurface, requiredFeatures, adapter );
            }
        }

        const std::span<const GPUAdapterInfo> adapters{ _gpuSelection._adapters.data(), _gpuSelection._adapters.size() };
        const GPUAdapterChoice choice = PickGPUAdapter( adapters, preferredGPUUUID, preferredGPUName );
        _gpuSelection._preferredUUID = string{ preferredGPUUUID.data(), preferredGPUUUID.size() };
        _gpuSelection._preferredName = string{ preferredGPUName.data(), preferredGPUName.size() };
        _gpuSelection._automaticIndex = PickGPUAdapter( adapters, {}, {} )._index;
        _gpuSelection._activeIndex = choice._index;
        _gpuSelection._outcome = choice._outcome;

        for ( size_t i = 0u; i < adapters.size(); ++i )
        {
            const GPUAdapterInfo& adapter = adapters[i];
            const U64 deviceLocalMiB = adapter._deviceLocalBytes / ( 1024u * 1024u );
            const string apiVersion = DescribeAPIVersion( adapter._apiVersion );
            const char* typeName = Names::gpuAdapterType[to_base( adapter._type )];
            const char* supportName = Names::gpuAdapterSupport[to_base( adapter._support )];
            Console::printfn( LOCALE_STR( "VK_DEVICE_CANDIDATE" ),
                              i,
                              adapter._name.c_str(),
                              typeName,
                              deviceLocalMiB,
                              apiVersion.c_str(),
                              adapter.supported() ? supportName : Util::StringFormat( "{} ({})", supportName, adapter._supportDetail.c_str() ).c_str(),
                              i == choice._index ? " (selected)" : "" );

            if ( RenderSmokeTest::Enabled() )
            {
                RenderSmokeTest::ReportGPUCandidate( i, i == choice._index, adapter.supported(), typeName, deviceLocalMiB, apiVersion.c_str(),
                                                     adapter.supported() ? "none" : supportName, adapter._uuid.data(), adapter._name.c_str() );
            }
        }

        if ( !GPUPreferenceHonoured( choice._outcome ) )
        {
            Console::warnfn( LOCALE_STR( "VK_GPU_PREFERENCE_FALLBACK" ),
                             preferredGPUName.empty() ? "<unnamed>" : string{ preferredGPUName.data(), preferredGPUName.size() }.c_str(),
                             preferredGPUUUID.empty() ? "<none>" : string{ preferredGPUUUID.data(), preferredGPUUUID.size() }.c_str(),
                             Names::gpuPreferenceOutcome[to_base( choice._outcome )] );
        }

        if ( RenderSmokeTest::Enabled() )
        {
            const string preferredUUID{ preferredGPUUUID.data(), preferredGPUUUID.size() };
            const string preferredName{ preferredGPUName.data(), preferredGPUName.size() };
            RenderSmokeTest::ReportGPUPreference( Names::gpuPreferenceOutcome[to_base( choice._outcome )],
                                                  preferredUUID.empty() ? "none" : preferredUUID.c_str(),
                                                  preferredName.empty() ? "none" : preferredName.c_str() );
            if ( !GPUPreferenceHonoured( choice._outcome ) && choice._index != INVALID_GPU_ADAPTER_INDEX )
            {
                RenderSmokeTest::Fail( "gpu_preference", Names::gpuPreferenceOutcome[to_base( choice._outcome )], RenderSmokeTest::GPU_PREFERENCE_FAILURE_EXIT );
            }
        }

        if ( choice._index == INVALID_GPU_ADAPTER_INDEX )
        {
            Console::errorfn( LOCALE_STR( "ERROR_VK_INIT" ),
                              physicalDeviceSelection ? "no suitable physical device" : physicalDeviceSelection.error().message().c_str() );
            return;
        }

        if ( RenderSmokeTest::Enabled() )
        {
            RenderSmokeTest::ReportGPU( adapters[choice._index]._uuid.data(), adapters[choice._index]._name.c_str() );
        }

        _physicalDevice = suitableDevices[suitableIndex[choice._index]];

        {
            // VK_EXT_descriptor_heap is not enabled/used yet (planned future descriptor model). Only log availability.
            U32 extensionCount = 0u;
            vkEnumerateDeviceExtensionProperties( _physicalDevice.physical_device, nullptr, &extensionCount, nullptr );
            vector<VkExtensionProperties> availableExtensions( extensionCount );
            vkEnumerateDeviceExtensionProperties( _physicalDevice.physical_device, nullptr, &extensionCount, availableExtensions.data() );

            bool descriptorHeapSupported = false;
            for ( const VkExtensionProperties& extension : availableExtensions )
            {
                if ( strcmp( extension.extensionName, "VK_EXT_descriptor_heap" ) == 0 )
                {
                    descriptorHeapSupported = true;
                    break;
                }
            }
            Console::printfn( LOCALE_STR( "VK_DESCRIPTOR_HEAP_INFO" ), descriptorHeapSupported ? "YES" : "NO" );
        }
        for ( const char* extension : {
            VK_EXT_EXTENDED_DYNAMIC_STATE_3_EXTENSION_NAME,
            VK_KHR_MAINTENANCE_7_EXTENSION_NAME,
            VK_KHR_MAINTENANCE_9_EXTENSION_NAME,
            VK_EXT_MESH_SHADER_EXTENSION_NAME,
            VK_EXT_MEMORY_BUDGET_EXTENSION_NAME,
            VK_KHR_CALIBRATED_TIMESTAMPS_EXTENSION_NAME,
        } )
        {
            _physicalDevice.enable_extension_if_present( extension );
        }
        if ( RenderSmokeTest::Enabled() )
        {
            _physicalDevice.enable_extensions_if_present( { VK_EXT_DEVICE_FAULT_EXTENSION_NAME } );
        }

        vkb::DeviceBuilder deviceBuilder{ _physicalDevice };

        VkPhysicalDeviceExtendedDynamicState3FeaturesEXT extendedDynamicState3Features{};
        extendedDynamicState3Features.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_EXTENDED_DYNAMIC_STATE_3_FEATURES_EXT;

        VkPhysicalDeviceMaintenance7FeaturesKHR maintenance7Features{};
        maintenance7Features.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_MAINTENANCE_7_FEATURES_KHR;

        VkPhysicalDeviceMaintenance9FeaturesKHR maintenance9Features{};
        maintenance9Features.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_MAINTENANCE_9_FEATURES_KHR;

        VkPhysicalDeviceFaultFeaturesEXT faultFeatures{};
        faultFeatures.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FAULT_FEATURES_EXT;

        VkPhysicalDeviceCustomBorderColorFeaturesEXT customBorderColourFeatures{};
        customBorderColourFeatures.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_CUSTOM_BORDER_COLOR_FEATURES_EXT;

        bool calibratedTimestampsEnabled = false;
        for ( const auto& extension : _physicalDevice.get_extensions() )
        {
            if ( extension == VK_EXT_EXTENDED_DYNAMIC_STATE_3_EXTENSION_NAME )
            {
                VkPhysicalDeviceFeatures2 features{};
                features.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2;
                features.pNext = &extendedDynamicState3Features;
                vkGetPhysicalDeviceFeatures2( _physicalDevice.physical_device, &features );
                if ( HasRequiredDynamicState3Features( extendedDynamicState3Features ) )
                {
                    extendedDynamicState3Features = {};
                    extendedDynamicState3Features.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_EXTENDED_DYNAMIC_STATE_3_FEATURES_EXT;
                    extendedDynamicState3Features.extendedDynamicState3ColorBlendEnable = VK_TRUE;
                    extendedDynamicState3Features.extendedDynamicState3ColorBlendEquation = VK_TRUE;
                    extendedDynamicState3Features.extendedDynamicState3ColorWriteMask = VK_TRUE;
                    supportsDynamicExtension3(true);
                    deviceBuilder.add_pNext(&extendedDynamicState3Features);
                }
            }
            else if ( extension == VK_EXT_CUSTOM_BORDER_COLOR_EXTENSION_NAME )
            {
                VkPhysicalDeviceFeatures2 features{};
                features.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2;
                features.pNext = &customBorderColourFeatures;
                vkGetPhysicalDeviceFeatures2( _physicalDevice.physical_device, &features );
                if ( customBorderColourFeatures.customBorderColors == VK_TRUE && customBorderColourFeatures.customBorderColorWithoutFormat == VK_TRUE )
                {
                    VkPhysicalDeviceCustomBorderColorPropertiesEXT customBorderColourProperties{};
                    customBorderColourProperties.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_CUSTOM_BORDER_COLOR_PROPERTIES_EXT;
                    VkPhysicalDeviceProperties2 properties{};
                    properties.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2;
                    properties.pNext = &customBorderColourProperties;
                    vkGetPhysicalDeviceProperties2( _physicalDevice.physical_device, &properties );

                    customBorderColourFeatures.pNext = nullptr;
                    supportsCustomBorderColours(true);
                    maxCustomBorderColourSamplers(customBorderColourProperties.maxCustomBorderColorSamplers);
                    deviceBuilder.add_pNext(&customBorderColourFeatures);
                }
            }
            else if ( extension == VK_KHR_MAINTENANCE_7_EXTENSION_NAME )
            {
                VkPhysicalDeviceFeatures2 features{};
                features.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2;
                features.pNext = &maintenance7Features;
                vkGetPhysicalDeviceFeatures2( _physicalDevice.physical_device, &features );
                if ( maintenance7Features.maintenance7 )
                {
                    supportsMaintenance7(true);
                    deviceBuilder.add_pNext(&maintenance7Features);
                }
            }
            else if ( extension == VK_KHR_MAINTENANCE_9_EXTENSION_NAME )
            {
                VkPhysicalDeviceFeatures2 features{};
                features.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2;
                features.pNext = &maintenance9Features;
                vkGetPhysicalDeviceFeatures2( _physicalDevice.physical_device, &features );
                if ( maintenance9Features.maintenance9 )
                {
                    // Lets exclusive buffers and qualifying optimal images change queue family without ownership transfers (decision 0035)
                    supportsMaintenance9(true);
                    deviceBuilder.add_pNext(&maintenance9Features);
                }
            }
            else if ( extension == VK_EXT_MESH_SHADER_EXTENSION_NAME )
            {
            }
            else if ( extension == VK_EXT_MEMORY_BUDGET_EXTENSION_NAME )
            {
                supportsMemoryBudget(true);
            }
            else if ( extension == VK_KHR_CALIBRATED_TIMESTAMPS_EXTENSION_NAME )
            {
                calibratedTimestampsEnabled = SupportsDeviceTimeDomain( instance.instance, _physicalDevice.physical_device );
            }
            else if ( extension == VK_EXT_DEVICE_FAULT_EXTENSION_NAME && RenderSmokeTest::Enabled() )
            {
                VkPhysicalDeviceFeatures2 features{};
                features.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2;
                features.pNext = &faultFeatures;
                vkGetPhysicalDeviceFeatures2( _physicalDevice.physical_device, &features );
                if ( CanEnableDeviceFault( true, true, faultFeatures.deviceFault == VK_TRUE ) )
                {
                    _deviceFaultEnabled = true;
                    _deviceFaultVendorBinary = faultFeatures.deviceFaultVendorBinary == VK_TRUE;
                    deviceBuilder.add_pNext( &faultFeatures );
                }
            }
        }

        auto vkbDevice = deviceBuilder.build();
        if (!vkbDevice)
        {
            Console::errorfn(LOCALE_STR("ERROR_VK_INIT"), vkbDevice.error().message().c_str());
            return;
        }

        _device = vkbDevice.value();
        RenderSmokeTest::ReportDeviceFaultSupport( _deviceFaultEnabled, _deviceFaultVendorBinary );
        if ( calibratedTimestampsEnabled )
        {
            _getCalibratedTimestamps = reinterpret_cast<PFN_vkGetCalibratedTimestampsKHR>(
                vkGetDeviceProcAddr( getVKDevice(), "vkGetCalibratedTimestampsKHR" ) );
        }

        const auto presentIndex = _device.get_queue_index(vkb::QueueType::present);
        if (presentIndex )
        {
            _presentQueueIndex = presentIndex.value();

            for ( U8 t = 0u; t < to_base( QueueType::COUNT ); ++t )
            {
                _queues[t] = getQueueInternal( static_cast<QueueType>(t), true);
            }

            if ( supportsMaintenance9() )
            {
                U32 familyCount = 0u;
                vkGetPhysicalDeviceQueueFamilyProperties2( _physicalDevice.physical_device, &familyCount, nullptr );
                if ( familyCount > 0u )
                {
                    vector<VkQueueFamilyProperties2> familyProps( familyCount );
                    vector<VkQueueFamilyOwnershipTransferPropertiesKHR> transferProps( familyCount );
                    for ( U32 i = 0u; i < familyCount; ++i )
                    {
                        transferProps[i] = {};
                        transferProps[i].sType = VK_STRUCTURE_TYPE_QUEUE_FAMILY_OWNERSHIP_TRANSFER_PROPERTIES_KHR;
                        familyProps[i] = {};
                        familyProps[i].sType = VK_STRUCTURE_TYPE_QUEUE_FAMILY_PROPERTIES_2;
                        familyProps[i].pNext = &transferProps[i];
                    }
                    vkGetPhysicalDeviceQueueFamilyProperties2( _physicalDevice.physical_device, &familyCount, familyProps.data() );
                    for ( VKQueue& queue : _queues )
                    {
                        if ( queue._index < familyCount )
                        {
                            queue._optimalImageTransferToQueueFamilies = transferProps[queue._index].optimalImageTransferToQueueFamilies;
                        }
                    }
                }
            }
        }
        else
        {
            Console::errorfn( LOCALE_STR( "ERROR_VK_INIT" ), presentIndex.error().message().c_str() );
        }
    }

    VKDevice::~VKDevice()
    {
        for ( VKQueue& queue : _queues )
        {
            if ( queue._pool != VK_NULL_HANDLE )
            {
                vkDestroyCommandPool( getVKDevice(), queue._pool, nullptr );
            }
        }
        
        if ( _device.device != VK_NULL_HANDLE )
        {
            vkb::destroy_device( _device );
        }
    }

    U32 VKDevice::getPresentQueueIndex() const noexcept
    {
        return _presentQueueIndex;
    }

    VKQueue VKDevice::getQueue( QueueType type ) const noexcept
    {
        return _queues[to_base(type)];
    }

    bool VKDevice::hasSeparateQueue( const QueueType type ) const noexcept
    {
        return IsSeparateQueueFamily( _queues[to_base( QueueType::GRAPHICS )]._index, _queues[to_base( type )]._index );
    }

    VKQueue VKDevice::getQueueInternal( const QueueType type, bool dedicated ) const noexcept
    {
        PROFILE_SCOPE_AUTO( Profiler::Category::Graphics );

        constexpr const char* QueueName[] = { "Graphics", "Compute", "Transfer" };
        constexpr vkb::QueueType VKBQueueType[] = {vkb::QueueType::graphics, vkb::QueueType::compute, vkb::QueueType::transfer};

        if ( getDevice() == nullptr )
        {
            Console::errorfn( LOCALE_STR( "ERROR_VK_INIT" ), "VKDevice::getQueueInternal error: no valid device found!");
            return {};
        }

        if ( type != QueueType::COMPUTE && type != QueueType::TRANSFER )
        {
            dedicated = false;
        }

        const vkb::QueueType vkbType = VKBQueueType[to_base(type)];

        // Dumb way of doing this, but VkBootstrap's Result& operator=(Result&& result) is missing a return statement and causes a compilation error
        const auto index = dedicated ? _device.get_dedicated_queue_index( vkbType ) : _device.get_queue_index( vkbType );
        if ( !index )
        {
            if ( dedicated )
            {
                Console::warnfn( LOCALE_STR( "WARN_VK_DEDICATED_QUEUE" ), QueueName[to_base(type)], index.error().message().c_str() );
                return getQueueInternal(type, false);
            }

            if ( type != QueueType::GRAPHICS )
            {
                // Integrated GPUs may expose a single family. The queue type then runs on the graphics queue (decision 0034).
                Console::printfn( LOCALE_STR( "VK_SHARED_QUEUE" ), QueueName[to_base( type )] );
                VKQueue shared = getQueueInternal( QueueType::GRAPHICS, false );
                shared._type = type;
                return shared;
            }

            Console::errorfn( LOCALE_STR( "ERROR_VK_DEDICATED_QUEUE" ), QueueName[to_base( type )], index.error().message().c_str() );
            return {};
        }

        const auto indexVal = index.value();
        VKQueue ret
        {
            ._queue = VK_NULL_HANDLE,
            ._pool = createCommandPool(indexVal, VK_COMMAND_POOL_CREATE_TRANSIENT_BIT | VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT),
            ._index = indexVal,
            ._type = type
        };
        
        vkGetDeviceQueue( _device.device, indexVal, 0u, &ret._queue );

        return ret;
    }

    VkDevice VKDevice::getVKDevice() const noexcept
    {
        return _device.device;
    }

    VkPhysicalDevice VKDevice::getVKPhysicalDevice() const noexcept
    {
        return _physicalDevice.physical_device;
    }

    const vkb::Device& VKDevice::getDevice() const noexcept
    {
        return _device;
    }

    const vkb::PhysicalDevice& VKDevice::getPhysicalDevice() const noexcept
    {
        return _physicalDevice;
    }

    VkCommandPool VKDevice::createCommandPool( const uint32_t queueFamilyIndex, const VkCommandPoolCreateFlags createFlags ) const
    {
        PROFILE_SCOPE_AUTO( Profiler::Category::Graphics );

        VkCommandPoolCreateInfo cmdPoolInfo = vk::commandPoolCreateInfo();
        cmdPoolInfo.queueFamilyIndex = queueFamilyIndex;
        cmdPoolInfo.flags = createFlags;
        VkCommandPool cmdPool;
        VK_CHECK( vkCreateCommandPool( getVKDevice(), &cmdPoolInfo, nullptr, &cmdPool ) );
        return cmdPool;
    }

    VkResult VKDevice::submitToQueue( const QueueType queue, const VkSubmitInfo& submitInfo, VkFence& fence ) const
    {
        PROFILE_SCOPE_AUTO( Profiler::Category::Graphics );

        // Submit command buffer to the queue and execute it.
        // "fence" will now block until the graphic commands finish execution
        VkResult submitResult = VK_SUCCESS;
        {
            UniqueLock<Mutex> w_lock( queueLock( queue ), std::defer_lock );
            {
                PROFILE_SCOPE( "Vulkan queue lock", Profiler::Category::Graphics );
                w_lock.lock();
            }
            s_smokeFailureState._queueSubmitActive = RenderSmokeTest::Enabled();
            {
                PROFILE_SCOPE( "vkQueueSubmit", Profiler::Category::Graphics );
                submitResult = vkQueueSubmit( _queues[to_base( queue )]._queue, 1, &submitInfo, fence );
            }
            s_smokeFailureState._queueSubmitActive = false;
        }

        return reportSubmitResult( "vkQueueSubmit", queue, submitResult, fence, submitInfo.waitSemaphoreCount, submitInfo.commandBufferCount, submitInfo.signalSemaphoreCount );
    }

    VkResult VKDevice::submitToQueue( const QueueType queue, const VkSubmitInfo2& submitInfo, VkFence fence ) const
    {
        PROFILE_SCOPE_AUTO( Profiler::Category::Graphics );

        VkResult submitResult = VK_SUCCESS;
        {
            UniqueLock<Mutex> w_lock( queueLock( queue ), std::defer_lock );
            {
                PROFILE_SCOPE( "Vulkan queue lock", Profiler::Category::Graphics );
                w_lock.lock();
            }
            s_smokeFailureState._queueSubmitActive = RenderSmokeTest::Enabled();
            {
                PROFILE_SCOPE( "vkQueueSubmit2", Profiler::Category::Graphics );
                submitResult = vkQueueSubmit2( _queues[to_base( queue )]._queue, 1, &submitInfo, fence );
            }
            s_smokeFailureState._queueSubmitActive = false;
        }

        return reportSubmitResult( "vkQueueSubmit2", queue, submitResult, fence, submitInfo.waitSemaphoreInfoCount, submitInfo.commandBufferInfoCount, submitInfo.signalSemaphoreInfoCount );
    }

    VkResult VKDevice::reportSubmitResult( const char* operation, const QueueType queue, const VkResult submitResult, const void* fence, const U32 waitCount, const U32 commandBufferCount, const U32 signalCount ) const
    {
        finishSmokeDeviceLossCheck( operation, submitResult );
        if ( submitResult != VK_SUCCESS )
        {
            Console::errorfn( "{} failed [queue={}, fence={}, waitSemaphores={}, commandBuffers={}, signalSemaphores={}]: {} ({})",
                              operation,
                              to_base( queue ),
                              fence,
                              waitCount,
                              commandBufferCount,
                              signalCount,
                              VKErrorString( submitResult ).c_str(),
                              static_cast<int>( submitResult ) );
        }

        return submitResult;
    }

    VkResult VKDevice::queuePresent( const QueueType queue, const VkPresentInfoKHR& presentInfo ) const
    {
        PROFILE_SCOPE_AUTO( Profiler::Category::Graphics );

        VkResult result = VK_SUCCESS;
        {
            LockGuard<Mutex> w_lock( queueLock( queue ) );
            result = vkQueuePresentKHR( _queues[to_base( queue )]._queue, &presentInfo );
        }
        if ( result == VK_ERROR_DEVICE_LOST && RenderSmokeTest::Enabled() )
        {
            ReportVulkanDeviceLost( "vkQueuePresentKHR", this );
        }
        return result;
    }

    Mutex& VKDevice::queueLock( const QueueType type ) const noexcept
    {
        const U8 index = to_base( type );
        for ( U8 i = 0u; i < index; ++i )
        {
            if ( _queues[i]._queue == _queues[index]._queue )
            {
                return _queueLocks[i];
            }
        }

        return _queueLocks[index];
    }

    VkResult VKDevice::waitIdle() const
    {
        VkResult result = VK_SUCCESS;
        {
            ScopedLock<Mutex, Mutex, Mutex> lock( _queueLocks[to_base(QueueType::GRAPHICS)],
                                                 _queueLocks[to_base(QueueType::COMPUTE)],
                                                 _queueLocks[to_base(QueueType::TRANSFER)] );
            result = vkDeviceWaitIdle( getVKDevice() );
        }
        if ( result == VK_ERROR_DEVICE_LOST && RenderSmokeTest::Enabled() )
        {
            ReportVulkanDeviceLost( "vkDeviceWaitIdle", this );
        }
        return result;
    }

    bool VKDevice::readGPUClock( U64& ticksOut ) const noexcept
    {
        if ( _getCalibratedTimestamps == nullptr )
        {
            return false;
        }

        VkCalibratedTimestampInfoKHR info{};
        info.sType      = VK_STRUCTURE_TYPE_CALIBRATED_TIMESTAMP_INFO_KHR;
        info.timeDomain = VK_TIME_DOMAIN_DEVICE_KHR;
        U64 maxDeviationNS = 0u;
        return _getCalibratedTimestamps( getVKDevice(), 1u, &info, &ticksOut, &maxDeviationNS ) == VK_SUCCESS;
    }

    void VKDevice::writeDeviceFaultInfo( std::FILE* output ) const noexcept
    {
        if ( !_deviceFaultEnabled || getVKDevice() == VK_NULL_HANDLE )
        {
            std::fprintf( output, "device_fault=unavailable\n" );
            return;
        }

        const auto getFault = reinterpret_cast<PFN_vkGetDeviceFaultInfoEXT>(
            vkGetDeviceProcAddr( getVKDevice(), "vkGetDeviceFaultInfoEXT" ) );
        if ( getFault == nullptr )
        {
            std::fprintf( output, "device_fault=entry_point_unavailable\n" );
            return;
        }

        VkDeviceFaultCountsEXT counts{};
        counts.sType = VK_STRUCTURE_TYPE_DEVICE_FAULT_COUNTS_EXT;
        VkResult result = getFault( getVKDevice(), &counts, nullptr );
        if ( result != VK_SUCCESS )
        {
            std::fprintf( output, "device_fault=query_failed result=%d\n", to_I32( result ) );
            return;
        }

        constexpr U32 MAX_FAULT_ENTRIES = 256u;
        constexpr U64 MAX_FAULT_BINARY_BYTES = 16u * 1024u * 1024u;
        const U32 availableAddresses = counts.addressInfoCount;
        const U32 availableVendors = counts.vendorInfoCount;
        const U64 availableBinaryBytes = counts.vendorBinarySize;
        counts.addressInfoCount = std::min( counts.addressInfoCount, MAX_FAULT_ENTRIES );
        counts.vendorInfoCount = std::min( counts.vendorInfoCount, MAX_FAULT_ENTRIES );
        counts.vendorBinarySize = _deviceFaultVendorBinary ? std::min( counts.vendorBinarySize, MAX_FAULT_BINARY_BYTES ) : 0u;

        try
        {
            std::vector<VkDeviceFaultAddressInfoEXT> addresses( counts.addressInfoCount );
            std::vector<VkDeviceFaultVendorInfoEXT> vendors( counts.vendorInfoCount );
            std::vector<U8> binary( to_size( counts.vendorBinarySize ) );
            VkDeviceFaultInfoEXT info{};
            info.sType = VK_STRUCTURE_TYPE_DEVICE_FAULT_INFO_EXT;
            info.pAddressInfos = addresses.empty() ? nullptr : addresses.data();
            info.pVendorInfos = vendors.empty() ? nullptr : vendors.data();
            info.pVendorBinaryData = binary.empty() ? nullptr : binary.data();
            result = getFault( getVKDevice(), &counts, &info );

            std::fprintf( output, "device_fault=result_%d addresses=%u/%u vendors=%u/%u binary_bytes=%" PRIu64 "/%" PRIu64 "\n",
                          to_I32( result ), counts.addressInfoCount, availableAddresses, counts.vendorInfoCount, availableVendors,
                          to_U64( counts.vendorBinarySize ), availableBinaryBytes );
            if ( result != VK_SUCCESS && result != VK_INCOMPLETE )
            {
                return;
            }

            std::fprintf( output, "device_fault_description=%.*s\n", VK_MAX_DESCRIPTION_SIZE, info.description );
            for ( size_t i = 0u; i < std::min( addresses.size(), to_size( counts.addressInfoCount ) ); ++i )
            {
                const VkDeviceFaultAddressInfoEXT& address = addresses[i];
                std::fprintf( output, "fault_address type=%d value=0x%" PRIx64 " precision=%" PRIu64 "\n",
                              to_I32( address.addressType ), to_U64( address.reportedAddress ), to_U64( address.addressPrecision ) );
            }
            for ( size_t i = 0u; i < std::min( vendors.size(), to_size( counts.vendorInfoCount ) ); ++i )
            {
                const VkDeviceFaultVendorInfoEXT& vendor = vendors[i];
                std::fprintf( output, "fault_vendor description=%.*s code=%" PRIu64 " data=%" PRIu64 "\n",
                              VK_MAX_DESCRIPTION_SIZE, vendor.description, to_U64( vendor.vendorFaultCode ), to_U64( vendor.vendorFaultData ) );
            }
            if ( !binary.empty() )
            {
                const size_t writtenSize = std::min( binary.size(), to_size( counts.vendorBinarySize ) );
                const bool saved = writtenSize > 0u && RenderSmokeTest::WriteDeviceFaultBinary( std::span{ binary.data(), writtenSize } );
                std::fprintf( output, "device_fault_binary=%s\n", saved ? "device-fault.bin" : "write_failed" );
            }
        }
        catch ( const std::bad_alloc& )
        {
            std::fprintf( output, "device_fault=allocation_failed\n" );
        }
    }

}; //namespace Divide
