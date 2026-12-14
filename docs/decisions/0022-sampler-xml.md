# 0022 · Sampler descriptors in XML

<!-- Copyright (c) 2026 DIVIDE-Studio -->

Adopted for material sampler XML and border colours.

## Context

The sampler loader once used fallbacks that differed from the descriptor defaults. It ignored `useRefCompare` while honouring a saved comparison function, so colour textures in scene XML were sampled with depth comparison. Custom border colours were stored but never reached Vulkan samplers.

## Decision

Read only the current layout in [SamplerDescriptor](../../Source/Platform/Video/Textures/SamplerDescriptor.cpp). A missing field takes the `SamplerDescriptor` default. An unknown value takes the default and logs a warning. Write the comparison function and the custom border colour only while they are in use. Keep custom border colours on both backends. Vulkan creates them without a format through `VK_EXT_custom_border_color` in [vkDevice](../../Source/Platform/Video/RenderBackend/Vulkan/vkDevice.cpp) and [vkSamplerObject](../../Source/Platform/Video/RenderBackend/Vulkan/Textures/vkSamplerObject.cpp). Where the device lacks that support, warn once and use the nearest built-in colour of the same integer or float type.

## Consequences

Convert scene XML from an older sampler layout once; the loader does not interpret it. Format-less custom borders need image views with the identity swizzle. Each distinct custom-border sampler descriptor counts against the device's custom border sampler limit; past it, and for packed 16-bit BGR(A) views that format-less custom borders cannot read, Vulkan also uses the nearest built-in colour. See the [round-trip tests](../../Source/UnitTests/Test-Engine/XMLSerializerTests.cpp).
