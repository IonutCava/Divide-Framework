/*
   Copyright (c) 2026 DIVIDE-Studio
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
#ifndef DVD_UV_TRANSFORM_H_
#define DVD_UV_TRANSFORM_H_

#include "Platform/Video/Headers/RenderAPIEnums.h"

namespace Divide
{
    /// How ToAffine interprets a UVTransform's offset, scale and rotation
    enum class UVTransformSpace : U8
    {
        /// KHR_texture_transform: uv' = T * R * S * uv (with V flip conjugation for Assimp-imported UVs)
        GLTF = 0u,
        /// Assimp TextureTransformStep bake: uv' = C + S * R * (uv + t - C), C = (0.5, 0.5)
        AssimpBake
    };

    /// A texture's UV transform. In GLTF space the values are KHR_texture_transform offset, scale and counter-clockwise
    /// rotation in radians about the UV origin. In AssimpBake space they are Assimp's aiUVTransform fields as its bake
    /// step used them (after that step's own angle normalisation).
    struct UVTransform
    {
        float2 _offset{ 0.f, 0.f };
        float2 _scale{ 1.f, 1.f };
        F32 _rotation{ 0.f };
        UVTransformSpace _space{ UVTransformSpace::GLTF };

        [[nodiscard]] bool isIdentity() const noexcept;
        [[nodiscard]] bool operator==( const UVTransform& other ) const noexcept;
    };

    /// The rows of the 2x3 affine map a material UV to the transformed UV: u' = dot(row0.xy, uv) + row0.z, v' = dot(row1.xy, uv) + row1.z.
    /// Material UVs are glTF UVs with V flipped (Assimp flips V on import), so the GLTF map conjugates the glTF matrix by that flip.
    struct UVAffine
    {
        float3 _row0{ 1.f, 0.f, 0.f };
        float3 _row1{ 0.f, 1.f, 0.f };
    };

    [[nodiscard]] UVAffine ToAffine( const UVTransform& transform ) noexcept;

    /// The rotation in degrees, as the editor and material XML show it
    [[nodiscard]] F32 RotationDegrees( const UVTransform& transform ) noexcept;
    /// The value to store as _rotation
    [[nodiscard]] F32 RotationFromDegrees( F32 degrees ) noexcept;

    /// Assimp's glTF importer stores KHR_texture_transform as an aiUVTransform with the rotation negated and the translation
    /// rewritten for a rotation about (0.5, 0.5) in V-flipped space. This recovers the authored offset, rotation and scale.
    [[nodiscard]] UVTransform UVTransformFromAssimpGLTF( const float2& translation, const float2& scaling, F32 rotation ) noexcept;

    /// Other formats use Assimp's own meaning, as its TextureTransformStep applied it: translate, rotate about (0.5, 0.5) when
    /// the rotation, after the step's own angle normalisation, exceeds half a degree, then scale about (0.5, 0.5). Stores those
    /// values in AssimpBake space so ToAffine matches the prior bake exactly, including non-uniform scale with rotation.
    /// When the source rotation is exactly zero, wrap-dependent whole-unit translations are folded the way Assimp's bake did
    /// (`wrapU` / `wrapV`). Returns false when that mapping has no exact KHR_texture_transform form (editor display only).
    [[nodiscard]] bool UVTransformFromAssimp( const float2& translation,
                                              const float2& scaling,
                                              F32 rotation,
                                              TextureWrap wrapU,
                                              TextureWrap wrapV,
                                              UVTransform& transformOut ) noexcept;

} //namespace Divide

#endif //DVD_UV_TRANSFORM_H_
