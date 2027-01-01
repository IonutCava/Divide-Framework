/*
   Copyright (c) 2018-2026 DIVIDE-Studio
   Copyright (c) 2009-2026 Ionut Cava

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
#ifndef DVD_RENDER_PASS_NODE_BUFFERED_DATA_H_
#define DVD_RENDER_PASS_NODE_BUFFERED_DATA_H_

namespace Divide {
    struct RenderPackage;

    static constexpr U8 TRANSFORM_IDX = 0u;
    static constexpr U8 MATERIAL_IDX = 1u;
    static constexpr U8 TEXTURES_IDX = 2u;

    class NodePreparationState
    {
    public:
        [[nodiscard]] bool claim( const U8 dataType, const U64 epoch ) noexcept
        {
            if ( dataType >= _epochs.size() || epoch == 0u )
            {
                DIVIDE_UNEXPECTED_CALL_MSG( "Invalid node preparation type or epoch" );
            }

            auto& stamp = _epochs[dataType];
            // Claims select a writer; the stage join, not this stamp, publishes its output.
            return stamp.load( std::memory_order_relaxed ) != epoch &&
                   stamp.exchange( epoch, std::memory_order_relaxed ) != epoch;
        }

    private:
        std::array<std::atomic<U64>, 2u> _epochs{};
    };

    [[nodiscard]] constexpr bool RequiresInstancedIndirection( const bool alreadyInstanced,
                                                               const bool materialInstanced,
                                                               const U32 instanceCount ) noexcept
    {
        return alreadyInstanced || materialInstanced || instanceCount > 1u;
    }

    [[nodiscard]] constexpr bool RequiresUniformIndirection( const bool instanced, const bool instanceDataFromBuffer ) noexcept
    {
        return instanced && !instanceDataFromBuffer;
    }

    [[nodiscard]] constexpr U32 IndirectionBaseInstance( const bool uniformIndirection, const U32 indirectionIndex ) noexcept
    {
        return uniformIndirection ? 0u : indirectionIndex + 1u;
    }

    struct TransformData
    {
        float4 _position; //(w - view-attached nodes only: projection scale, otherwise 0)
        float4 _scale; //(w - unused)
        float4 _rotation;
    };

    struct NodeTransformData
    {
        TransformData _transform;
        TransformData _prevTransform; //_scale.w = animation frame drawn in the previous render frame
        float4        _boundingSphere;
        float4        _data; //x = animation frame, y = bone count, z = LoDLevel, w = 4x8u: occlusion cull flag, unused, casts local shadows, unused
    };

    /// Decides what a node's motion vector starts from
    class DrawnTransformHistory
    {
    public:
        /// Returns the transform drawn last, or the current one if the node jumped since then or was never drawn
        [[nodiscard]] const TransformData& advance( const TransformData& lastDrawn,
                                                    const TransformData& current,
                                                    const U32 snapCount ) noexcept
        {
            return std::exchange( _snapCount, snapCount ) == snapCount ? lastDrawn : current;
        }

    private:
        U32 _snapCount{ 0u }; //< TransformComponent::Values::_snapCount of the transform drawn last
    };

    struct NodeMaterialData
    {
        //base colour
        FColour4 _albedo;
        //rgb - emissive
        //a   - parallax factor
        float4 _emissiveAndParallax;
        //rgb - ambientColour (Don't really need this. To remove eventually, but since we have the space, might as well)
        //a - reserved
        float4 _colourData;
        //x = 4x8U: occlusion, metallic, roughness, isDoubleSided
        //y = 4x8U: specular.r, specular.g, specular.b (specular-glossiness F0), use packed OMR
        //z = 4x8U: bump method, shadingMode, reserved, reserved
        //w = Probe lookup index + 1 (0 = sky cubemap)
        uint4 _data;
        //x = 4x8U: tex op Unit0, tex op Unit1, tex op Specular, Emissive
        //y = 4x8U: tex op Occlusion, tex op Metalness, tex op Roughness, tex op Opcaity
        //z = 4x8U: use albedo texture alpha channel, use opacity map alpha channel, specular Factor, gloss Factor
        //w = 4x8u: receives shadows, reserved, reserved, reserved
        uint4 _textureOperations;
        //x = normal scale, y = occlusion strength, z = alpha cutoff, w = reserved. Authored values, never clamped
        float4 _factors;
    };

    struct NodeIndirectionData
    {
        static constexpr U32 INVALID_IDX = U32_MAX;

        U32 _transformIDX = INVALID_IDX;
        U32 _materialIDX = INVALID_IDX;
        U32 _instanceDataOffset = 0u;
        U32 _padding__1 = 0u;

        constexpr bool setInstanceDataOffset( const U32 offset ) noexcept
        {
            if ( _instanceDataOffset == offset )
            {
                return false;
            }
            _instanceDataOffset = offset;
            return true;
        }
    };

    [[nodiscard]] size_t HashMaterialData(const NodeMaterialData& dataIn);

    void SetNodeIndirectionIndex( RenderPackage& package, bool uniformIndirection, U32 indirectionIndex ) noexcept;

} //namespace Divide

#endif //DVD_RENDER_PASS_NODE_BUFFERED_DATA_H_
