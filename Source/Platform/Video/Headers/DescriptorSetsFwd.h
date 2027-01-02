/*
Copyright (c) 2018 DIVIDE-Studio
Copyright (c) 2009 Ionut Cava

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
#ifndef DVD_DESCRIPTOR_SETS_FWD_H_
#define DVD_DESCRIPTOR_SETS_FWD_H_

#include "Platform/Video/Headers/RenderAPIEnums.h"

namespace Divide
{
    class Texture;
    class ShaderBuffer;

    struct DescriptorSet;
    struct DescriptorSetBinding;
    struct SamplerDescriptor;

    constexpr U8 MAX_BINDINGS_PER_DESCRIPTOR_SET = 16u;

    // Descriptor slots, one enum per descriptor set. Each value is the binding index inside its set. Registration,
    // binding and shader declarations all name slots through these, never by number: GFXDevice::RegisterDescriptorSetLayouts()
    // registers every value, and shaders write DESCRIPTOR_SET_RESOURCE(PER_FRAME, SHADOW_SINGLE) using the names below.
    // PER_FRAME, PER_PASS and PER_BATCH slots have one fixed meaning each. PER_DRAW slots are reused by every draw
    // and dispatch, so they are named by resource type only.
    enum class PerFrameSlot : U8
    {
        ENV_PREFILTERED = 0,
        ENV_IRRADIANCE,
        BRDF_LUT,
        WORLD_AO,
        SHADOW_SINGLE,
        SHADOW_LAYERED,
        SHADOW_CUBE,
        PROBE_DATA,
        SCENE_DATA,
        LIGHT_SHADOW,
        DECAL_RECORDS,
        CSM_CASTER_DEPTH,
        DECAL_COLOUR_ARRAY,
        DECAL_NORMAL_ARRAY,
        DECAL_SURFACE_ARRAY,
        CLOUD_SHADOW,
        COUNT
    };

    enum class PerPassSlot : U8
    {
        SCENE_NORMALS = 0,
        DEPTH,
        SCENE_NORMALS_MS,
        SSR_SAMPLE,
        SSAO_SAMPLE,
        TREE_DATA,
        GRASS_DATA,
        ATOMIC_COUNTER,
        LIGHT_SCENE,
        LIGHT_NORMAL,
        LIGHT_INDICES,
        LIGHT_GRID,
        LIGHT_CLUSTER_AABB,
        LIGHT_GLOBAL_INDEX_COUNT,
        COMPACTED_INSTANCE_DATA,
        VISIBLE_INSTANCE_COUNTS,
        COUNT
    };

    enum class PerBatchSlot : U8
    {
        CMD_BUFFER = 0,
        CAM_BLOCK,
        GPU_COMMANDS,
        NODE_TRANSFORM_DATA,
        NODE_INDIRECTION_DATA,
        NODE_MATERIAL_DATA,
        NODE_MATERIAL_EXTENSIONS,
        SKIN_PALETTES,
        SKINNED_VERTICES,
        SKIN_SOURCE_VERTICES,
        COUNT
    };

    enum class PerDrawSlot : U8
    {
        TEX_0 = 0,
        TEX_1,
        TEX_2,
        TEX_3,
        TEX_4,
        TEX_5,
        TEX_6,
        TEX_7,
        TEX_8,
        TEX_9,
        TEX_10,
        TEX_11,
        IMAGE_0,
        SSBO_0,
        UBO_0,
        UBO_1,
        COUNT
    };

    namespace Names
    {
        static constexpr const char* perFrameSlot[] = {
            "ENV_PREFILTERED", "ENV_IRRADIANCE", "BRDF_LUT", "WORLD_AO", "SHADOW_SINGLE", "SHADOW_LAYERED", "SHADOW_CUBE",
            "PROBE_DATA", "SCENE_DATA", "LIGHT_SHADOW", "DECAL_RECORDS", "CSM_CASTER_DEPTH", "DECAL_COLOUR_ARRAY",
            "DECAL_NORMAL_ARRAY", "DECAL_SURFACE_ARRAY", "CLOUD_SHADOW"
        };

        static constexpr const char* perPassSlot[] = {
            "SCENE_NORMALS", "DEPTH", "SCENE_NORMALS_MS", "SSR_SAMPLE", "SSAO_SAMPLE", "TREE_DATA", "GRASS_DATA", "ATOMIC_COUNTER",
            "LIGHT_SCENE", "LIGHT_NORMAL", "LIGHT_INDICES", "LIGHT_GRID", "LIGHT_CLUSTER_AABB", "LIGHT_GLOBAL_INDEX_COUNT",
            "COMPACTED_INSTANCE_DATA", "VISIBLE_INSTANCE_COUNTS"
        };

        static constexpr const char* perBatchSlot[] = {
            "CMD_BUFFER", "CAM_BLOCK", "GPU_COMMANDS", "NODE_TRANSFORM_DATA", "NODE_INDIRECTION_DATA", "NODE_MATERIAL_DATA",
            "NODE_MATERIAL_EXTENSIONS", "SKIN_PALETTES", "SKINNED_VERTICES", "SKIN_SOURCE_VERTICES"
        };

        static constexpr const char* perDrawSlot[] = {
            "TEX_0", "TEX_1", "TEX_2", "TEX_3", "TEX_4", "TEX_5", "TEX_6", "TEX_7", "TEX_8", "TEX_9", "TEX_10", "TEX_11",
            "IMAGE_0", "SSBO_0", "UBO_0", "UBO_1"
        };
    } // namespace Names

    static_assert( std::size( Names::perFrameSlot ) == to_base( PerFrameSlot::COUNT ) );
    static_assert( std::size( Names::perPassSlot ) == to_base( PerPassSlot::COUNT ) );
    static_assert( std::size( Names::perBatchSlot ) == to_base( PerBatchSlot::COUNT ) );
    static_assert( std::size( Names::perDrawSlot ) == to_base( PerDrawSlot::COUNT ) );
    static_assert( to_base( PerFrameSlot::COUNT ) <= MAX_BINDINGS_PER_DESCRIPTOR_SET );
    static_assert( to_base( PerPassSlot::COUNT ) <= MAX_BINDINGS_PER_DESCRIPTOR_SET );
    static_assert( to_base( PerBatchSlot::COUNT ) <= MAX_BINDINGS_PER_DESCRIPTOR_SET );
    static_assert( to_base( PerDrawSlot::COUNT ) <= MAX_BINDINGS_PER_DESCRIPTOR_SET );

    [[nodiscard]] constexpr DescriptorSetUsage UsageOf( PerFrameSlot ) noexcept { return DescriptorSetUsage::PER_FRAME; }
    [[nodiscard]] constexpr DescriptorSetUsage UsageOf( PerPassSlot )  noexcept { return DescriptorSetUsage::PER_PASS; }
    [[nodiscard]] constexpr DescriptorSetUsage UsageOf( PerBatchSlot ) noexcept { return DescriptorSetUsage::PER_BATCH; }
    [[nodiscard]] constexpr DescriptorSetUsage UsageOf( PerDrawSlot )  noexcept { return DescriptorSetUsage::PER_DRAW; }

    template<typename T>
    concept DescriptorSlot = requires( T slot ) { UsageOf( slot ); };

    enum class DescriptorSetBindingType : U8
    {
        COMBINED_IMAGE_SAMPLER,
        IMAGE,
        UNIFORM_BUFFER_STATIC,
        SHADER_STORAGE_BUFFER_STATIC,
        UNIFORM_BUFFER_DYNAMIC,
        SHADER_STORAGE_BUFFER_DYNAMIC,
        INDIRECT_BUFFER, ///< Draw/dispatch indirect argument buffer. Not visible to shaders.
        COUNT
    };

    FORCE_INLINE bool IsDescriptorSetBindingTypeDynamic( const DescriptorSetBindingType type ) noexcept
    {
        return type == DescriptorSetBindingType::UNIFORM_BUFFER_DYNAMIC ||
               type == DescriptorSetBindingType::SHADER_STORAGE_BUFFER_DYNAMIC;
    }

    struct DescriptorSetEntry
    {
        DescriptorSet* _set{ nullptr };
        DescriptorSetUsage _usage{ DescriptorSetUsage::COUNT };
        bool _isDirty{ false };
        const std::array<U64, MAX_BINDINGS_PER_DESCRIPTOR_SET>* _stableBindingRevisions{ nullptr };
    };

    using DescriptorSetEntries = std::array<DescriptorSetEntry, to_base( DescriptorSetUsage::COUNT )>;
} // namespace Divide

#endif //DVD_DESCRIPTOR_SETS_FWD_H_
