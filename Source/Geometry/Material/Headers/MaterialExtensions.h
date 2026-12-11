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
#ifndef DVD_MATERIAL_EXTENSIONS_H_
#define DVD_MATERIAL_EXTENSIONS_H_

#include "UVTransform.h"

namespace Divide
{
    /// Optional per-material GPU data, stored in one buffer of float4: texture transforms now, other glTF material
    /// extensions (sheen, clearcoat, ...) as later sections. NodeMaterialData::_factors.w holds a block's offset as uint
    /// bits; offset 0 means the material has no block. Layout contract: docs/architecture/rendering.md, "Material extension blocks".
    namespace MaterialExtensions
    {
        enum class Feature : U32
        {
            TEXTURE_TRANSFORMS = 1u << 0u,
            /// Bit 1 is reserved for dielectric specular, whose section will sit between the transforms and this one
            TRANSMISSION = 1u << 2u
        };

        /// Header (one float4, uint bits): x = feature bits, y = mask of texture slots with a transform, z and w reserved (0)
        constexpr U32 HEADER_SIZE = 1u;
        /// Two float4 per transformed slot, in ascending slot order: (row0.xyz, 0), (row1.xyz, 0). See UVAffine
        constexpr U32 TRANSFORM_STRIDE = 2u;
        /// Texture slots a transform mask can describe: one bit each in the header's y
        constexpr U32 MAX_TRANSFORM_SLOTS = 32u;
        /// One float4 after the earlier sections: (KHR_materials_transmission factor, 0, 0, 0). y, z and w are reserved
        constexpr U32 TRANSMISSION_STRIDE = 1u;

        /// Builds a material's block from one transform per texture slot and its transmission factor. Slots without a
        /// texture or with the identity transform are skipped, and so is a transmission of 0. Clears blockOut when the
        /// material needs no block.
        void BuildBlock( std::span<const UVTransform> slotTransforms, std::span<const bool> slotHasTexture, F32 transmission, vector<float4>& blockOut );
    } //namespace MaterialExtensions

    /// Shares identical blocks between materials and hands out their offsets. Blocks change when a material is edited or
    /// loaded, not per frame; the renderer copies changed data to the GPU once per frame (sync).
    class MaterialExtensionPool
    {
       public:
        MaterialExtensionPool();

        /// Offset of a block with this content, added if new. Never 0 for a non-empty block. Every acquire needs a release.
        [[nodiscard]] U32 acquire( std::span<const float4> block );
        void release( U32 offset );

        /// Grows mirrorOut to the pool size and copies the data changed since the last sync. Returns false when nothing changed.
        [[nodiscard]] bool sync( vector<float4>& mirrorOut, U32& firstChangedOut, U32& lastChangedOut );

        [[nodiscard]] size_t size() const;
        [[nodiscard]] size_t blockCount() const;
        void clear();

       private:
        struct Block
        {
            size_t _hash{ 0u };
            U32 _offset{ 0u };
            U32 _size{ 0u };
            U32 _refCount{ 0u };
        };

        struct FreeRange
        {
            U32 _offset{ 0u };
            U32 _size{ 0u };
        };

        void markDirty( U32 first, U32 last ) noexcept;

        mutable Mutex _lock;
        vector<float4> _data;
        vector<Block> _blocks;
        vector<FreeRange> _freeRanges;
        U32 _dirtyFirst{ U32_MAX };
        U32 _dirtyLast{ 0u };
    };

} //namespace Divide

#endif //DVD_MATERIAL_EXTENSIONS_H_
