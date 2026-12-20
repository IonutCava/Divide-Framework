/*
   Copyright (c) 2026 DIVIDE-Studio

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
#ifndef DVD_LEGACY_MATERIAL_CONVERSION_H_
#define DVD_LEGACY_MATERIAL_CONVERSION_H_

#include "Core/Math/Headers/MathHelper.h"

/// Converts Blinn-Phong material parameters to metallic-roughness. See Docs/Decisions/0013-legacy-material-conversion.md.
namespace Divide::LegacyMaterial
{
    /// Node XML saved before the conversion stored the exponent remapped from [0, 1000] to [0, 255].
    constexpr F32 SAVED_SHININESS_RANGE = 255.f;
    constexpr F32 AUTHORED_SHININESS_RANGE = 1000.f;
    /// The shading mode name node XML used for Blinn-Phong materials.
    constexpr const char* BLINN_PHONG_NAME = "BLINN_PHONG";
    /// Assimp's ASE loader multiplies the file's *MATERIAL_SHINE by this.
    constexpr F32 ASSIMP_ASE_SHININESS_SCALE = 15.f;
    /// 3ds Max writes *MATERIAL_SHINE as a glossiness in [0, 1], and its Blinn shader uses the exponent 2^(10 * glossiness).
    constexpr F32 MAX_GLOSSINESS_EXPONENT_SCALE = 10.f;

    /// A Blinn-Phong lobe of exponent n has the width of a GGX lobe with alpha = sqrt(2 / (n + 2)).
    /// Roughness is perceptual (alpha = roughness^2), hence the fourth root.
    [[nodiscard]] inline F32 BlinnPhongExponentToRoughness( const F32 exponent ) noexcept
    {
        return std::pow( 2.f / (std::max( exponent, 0.f ) + 2.f), 0.25f );
    }

    /// AC3D writes the exponent itself, which is above 1 in practice; 3ds Max writes a glossiness in [0, 1].
    /// A zero stays zero, so a missing highlight still converts to a fully rough surface.
    [[nodiscard]] inline F32 AseShininessToExponent( const F32 assimpShininess ) noexcept
    {
        const F32 fileValue = std::max( assimpShininess / ASSIMP_ASE_SHININESS_SCALE, 0.f );
        if ( fileValue > 0.f && fileValue <= 1.f )
        {
            return std::exp2( MAX_GLOSSINESS_EXPONENT_SCALE * fileValue );
        }
        return fileValue;
    }

    [[nodiscard]] constexpr F32 SavedShininessToExponent( const F32 savedShininess ) noexcept
    {
        return std::max( savedShininess, 0.f ) * (AUTHORED_SHININESS_RANGE / SAVED_SHININESS_RANGE);
    }

    /// Converted materials keep a fixed dielectric F0, so the specular intensity k cannot dim the highlight.
    /// It widens it instead: the normalised Blinn-Phong peak is k (n + 8) / (8 pi), and this returns the exponent
    /// of the white lobe with the same peak. White specular keeps its exponent; black specular gives 0.
    /// Intensity above 1 cannot make a highlight brighter than F0 allows, so it is clamped rather than sharpening the lobe.
    [[nodiscard]] constexpr F32 EffectiveExponent( const FColour3& specularColour, const F32 exponent ) noexcept
    {
        const F32 intensity = std::clamp( std::max( { specularColour.r, specularColour.g, specularColour.b } ), 0.f, 1.f );
        return std::max( intensity * (std::max( exponent, 0.f ) + 8.f) - 8.f, 0.f );
    }

    [[nodiscard]] inline F32 Roughness( const FColour3& specularColour, const F32 exponent ) noexcept
    {
        return BlinnPhongExponentToRoughness( EffectiveExponent( specularColour, exponent ) );
    }
} //namespace Divide::LegacyMaterial

#endif //DVD_LEGACY_MATERIAL_CONVERSION_H_
