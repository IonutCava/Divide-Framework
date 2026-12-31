/*
   Copyright (c) 2026 DIVIDE-Studio
   Copyright (c) 2009-2026 Ionut Cava

   This file is part of DIVIDE Framework.
   SPDX-License-Identifier: MIT
*/

#pragma once

namespace Divide
{
    struct LightContribution
    {
        F32 _intensity;
        bool _visible;
    };

    /// Scene inputs shared by all views and effects for one render.
    struct LightingFrame
    {
        I64 _modulatedLightGUID = -1;
        I64 _sceneGUID = -1;
        U64 _worldAORevision = 0u;
        std::array<F32, 2> _staticHeightRange{};
        std::array<F32, 2> _visibilityDistances{};
        /// See SceneRenderState::worldAOCeiling
        F32 _worldAOCeiling = F32_MAX;
        F32 _intensityScale = 1.f;
        F32 _ambientScale = 1.f; ///< For the flat ambient light that comes from the modulated light
        bool _renderGeometry = false;
        bool _renderWireframe = false;

        [[nodiscard]] constexpr LightContribution resolve( const I64 lightGUID, const F32 authoredIntensity ) const noexcept
        {
            // An authored zero-intensity light can still own a shadow slot.
            const F32 scale = lightGUID == _modulatedLightGUID ? _intensityScale : 1.f;
            return { authoredIntensity * scale, scale > 0.f };
        }

        [[nodiscard]] constexpr F32 ambientScale( const I64 lightGUID ) const noexcept
        {
            return lightGUID == _modulatedLightGUID ? _ambientScale : 1.f;
        }
    };
} // namespace Divide
