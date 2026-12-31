/*
   Copyright (c) 2026 DIVIDE-Studio

   This file is part of DIVIDE Framework.
   SPDX-License-Identifier: MIT
*/

#pragma once
#ifndef DVD_DECAL_TYPES_H_
#define DVD_DECAL_TYPES_H_

#include "Platform/Video/Headers/RenderStagePass.h"

namespace Divide
{
namespace Decals
{
    /// Channel order of the definitions table, shared with decalInput.cmn
    enum class Channel : U8
    {
        ALBEDO = 0u,
        NORMAL,
        ROUGHNESS,
        METALNESS,
        OCCLUSION,
        EMISSIVE,
        COUNT
    };

    /// Values match DECAL_BLEND_* in common/decalMath.cmn
    enum class BlendMode : U8
    {
        ALPHA = 0u,
        MULTIPLY = 1u,
        ADD = 2u,
        COUNT
    };

    /// Texture layer value for "this definition does not use the array"
    constexpr U8 NO_LAYER = 255u;
    /// Slot value returned when a slot could not be allocated
    constexpr U32 INVALID_SLOT = U32_MAX;
    constexpr U16 INVALID_DEFINITION = U16_MAX;
    /// Decal layers a receiver material accepts by default
    constexpr U8 DEFAULT_LAYER_MASK = Config::Decals::DEFAULT_LAYER_MASK;

    namespace DefinitionFlags
    {
        constexpr U8 HAS_HEIGHT = 1u << 0u;
        constexpr U8 SELF_SHADOW = 1u << 1u;
        /// The normal bends around the decal's own axis instead of the receiver's. Matches DECAL_PROJECTED_NORMAL in decals.frag
        constexpr U8 PROJECTED_NORMAL = 1u << 2u;
    }

    /// One instance slot as the shaders read it (DecalRecord in decalInput.cmn)
    struct RecordGPU
    {
        /// World space to decal space rows: xyz is a box axis divided by the box size, w the translation
        std::array<float4, 3> _worldToDecal{};
        /// xy scale and zw offset of the UV sub-rectangle
        float4 _uvScaleOffset{ 1.f, 1.f, 0.f, 0.f };
        /// rgb linear tint, a opacity
        FColour4 _tintOpacity{ 1.f, 1.f, 1.f, 1.f };
        /// x spawn time (ms, float bits), y lifetime (ms, float bits, 0 = forever),
        /// z definition index (16 bits) | flags << 16 | projects-onto mask << 24, w fade-out duration (ms, float bits)
        uint4 _packed{ 0u, 0u, 0u, 0u };
    };
    static_assert(sizeof( RecordGPU ) == 96u, "RecordGPU must match DecalRecord in decalInput.cmn");

    /// One definitions-table entry as the shaders read it (DecalDefinition in decalInput.cmn)
    struct DefinitionGPU
    {
        /// Angle fade start and end cosines, fade distance start and end in metres
        float4 _fades{ 0.5f, 0.17364818f, 0.f, 0.f };
        /// Parallax scale, parallax distance, minimum and maximum march steps
        float4 _parallax{ 0.f, 0.f, 0.f, 0.f };
        /// Six 8-bit channel strengths in Channel order, then 16 reserved bits
        uint2 _strengths{ 0u, 0u };
        /// Six 4-bit blend modes in Channel order, then 8 reserved bits
        U32 _blendModes{ 0u };
        /// Colour, normal and surface layers (8 bits each), then 8 bits of DefinitionFlags
        U32 _layers{ 0u };
    };
    static_assert(sizeof( DefinitionGPU ) == 48u, "DefinitionGPU must match DecalDefinition in decalInput.cmn");

    /// The shared look of every decal that uses it. Data, loaded at scene load.
    struct Definition
    {
        std::array<F32, to_base( Channel::COUNT )> _strengths{ 1.f, 1.f, 1.f, 1.f, 1.f, 1.f };
        /// The normal channel supports only ALPHA; DecalStore rejects definitions that ask for another normal mode
        std::array<BlendMode, to_base( Channel::COUNT )> _blendModes{};
        /// Angle between the receiver normal and the decal's +Z at which the fade starts and ends
        Angle::DEGREES_F _angleFadeStart{ 60.f };
        Angle::DEGREES_F _angleFadeEnd{ 80.f };
        /// Camera distance in metres at which the decal starts and finishes fading. An end of 0 never fades.
        F32 _fadeStartDistance{ 0.f };
        F32 _fadeEndDistance{ 0.f };
        F32 _parallaxScale{ 0.f };
        F32 _parallaxDistance{ 0.f };
        U8 _parallaxMinSteps{ 8u };
        U8 _parallaxMaxSteps{ 32u };
        U8 _colourLayer{ NO_LAYER };
        U8 _normalLayer{ NO_LAYER };
        U8 _surfaceLayer{ NO_LAYER };
        U8 _flags{ 0u };
        /// Higher priorities win the visible and cluster caps over lower ones
        U8 _sortPriority{ 0u };
        /// Decal layers this definition projects onto
        U8 _projectsOntoMask{ DEFAULT_LAYER_MASK };
    };

    /// One placed box. The axes are unit length and orthogonal; the decal projects along -_axisZ.
    struct Placement
    {
        float4 _uvScaleOffset{ 1.f, 1.f, 0.f, 0.f };
        float3 _position{ 0.f, 0.f, 0.f };
        float3 _axisX{ 1.f, 0.f, 0.f };
        float3 _axisY{ 0.f, 1.f, 0.f };
        float3 _axisZ{ 0.f, 0.f, 1.f };
        /// Box size in metres along X, Y and Z
        float3 _size{ 1.f, 1.f, 1.f };
        FColour3 _tint{ 1.f, 1.f, 1.f };
        F32 _opacity{ 1.f };
        F32 _spawnTimeMS{ 0.f };
        /// 0 = forever
        F32 _lifetimeMS{ 0.f };
        F32 _fadeOutMS{ 0.f };
        U16 _definition{ 0u };
        U8 _flags{ 0u };
    };

    /// Decals apply in the display view and in planar reflection and refraction views; never in cube views
    /// (environment probes and cube reflectors), node previews or shadow passes.
    [[nodiscard]] constexpr bool StageReceivesDecals( const RenderStage stage, const RenderStagePass::VariantType variant ) noexcept
    {
        switch ( stage )
        {
            case RenderStage::DISPLAY:
                return true;
            case RenderStage::REFLECTION:
            case RenderStage::REFRACTION:
                return variant != static_cast<RenderStagePass::VariantType>( ReflectorType::CUBE );
            case RenderStage::NODE_PREVIEW:
            case RenderStage::SHADOW:
            case RenderStage::COUNT:
            default:
                break;
        }
        return false;
    }

    /// Stages whose cluster index buffers carry decal slices
    [[nodiscard]] constexpr bool StageHasDecalSlices( const RenderStage stage ) noexcept
    {
        return stage == RenderStage::DISPLAY || stage == RenderStage::REFLECTION || stage == RenderStage::REFRACTION;
    }

    [[nodiscard]] constexpr U32 ResolveDecalsPerCluster( const U32 configured ) noexcept
    {
        return configured == 0u ? 1u : ( configured > Config::Decals::MAX_DECALS_PER_CLUSTER ? Config::Decals::MAX_DECALS_PER_CLUSTER : configured );
    }

    [[nodiscard]] constexpr U32 ResolveVisibleCap( const U32 configured ) noexcept
    {
        return configured == 0u ? 1u : ( configured > Config::Decals::MAX_VISIBLE_DECALS_PER_VIEW ? Config::Decals::MAX_VISIBLE_DECALS_PER_VIEW : configured );
    }

    [[nodiscard]] RecordGPU PackRecord( const Placement& placement, U8 projectsOntoMask ) noexcept;
    [[nodiscard]] DefinitionGPU PackDefinition( const Definition& definition ) noexcept;
    /// Radius of the sphere around the box centre that encloses the box
    [[nodiscard]] F32 BoundingRadius( const float3& size ) noexcept;

} // namespace Decals
} // namespace Divide

#endif //DVD_DECAL_TYPES_H_
