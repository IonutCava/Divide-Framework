// Copyright (c) 2026 DIVIDE-Studio

#include "Headers/SkinBounds.h"
#include "Headers/AnimationEvaluator.h"
#include "Core/Math/BoundingVolumes/Headers/OBB.h"

namespace Divide::Animation
{
    namespace
    {
        [[nodiscard]] vector<mat4<F32>> InvertibleOrIdentity( const std::span<const mat4<F32>> matrices )
        {
            vector<mat4<F32>> ret;
            ret.reserve( matrices.size() );
            for ( const mat4<F32>& matrix : matrices )
            {
                ret.push_back( std::isnormal( matrix.det() ) ? matrix : MAT4_IDENTITY );
            }
            return ret;
        }

        [[nodiscard]] vector<mat4<F32>> Inverses( const vector<mat4<F32>>& matrices )
        {
            vector<mat4<F32>> ret;
            ret.reserve( matrices.size() );
            for ( const mat4<F32>& matrix : matrices )
            {
                ret.push_back( matrix.getInverse() );
            }
            return ret;
        }
    } // namespace

    bool SkinBounds::hasHitVolumes() const noexcept
    {
        return std::any_of( _entries.begin(), _entries.end(), []( const Entry& entry )
        {
            return !IsEmpty( entry._hitBox );
        } );
    }

    SkinBoundsBuilder::SkinBoundsBuilder( const std::span<const mat4<F32>> inverseBind, const bool useDualQuaternions )
        : _inverseBind( InvertibleOrIdentity( inverseBind ) )
        , _bind( Inverses( _inverseBind ) )
        , _joints( std::span<const mat4<F32>>{ _inverseBind.data(), _inverseBind.size() } )
        , _useDualQuaternions( useDualQuaternions )
    {
        _unskinned.reset();
    }

    void SkinBoundsBuilder::add( const float3& position, const vec4<U8>& boneIndices, const vec4<U8>& packedWeights ) noexcept
    {
        bool isSkinned = false;
        for ( U8 i = 0u; i < 4u; ++i )
        {
            isSkinned = isSkinned || (packedWeights[i] > 0u && boneIndices[i] < _inverseBind.size());
        }

        if ( isSkinned )
        {
            _joints.add( position, boneIndices, packedWeights );
            return;
        }

        // With no weights the shader's dual quaternion is the identity, but its blended matrix is zero
        _unskinned.add( _useDualQuaternions ? position : VECTOR3_ZERO );
    }

    void SkinBoundsBuilder::finish( const F32 padding, const std::span<const U64> hitTags, SkinBounds& boundsOut )
    {
        DIVIDE_ASSERT( hitTags.empty() || hitTags.size() == _inverseBind.size() );

        JointBounds joints;
        _joints.finish( joints );

        boundsOut._entries.clear();
        for ( size_t p = 0u; p < joints._cull.size(); ++p )
        {
            if ( !IsEmpty( joints._cull[p] ) )
            {
                boundsOut._entries.push_back( { ._bind         = _bind[p],
                                                ._box          = joints._cull[p],
                                                ._hitBox       = joints._hit[p],
                                                ._hitTag       = hitTags.empty() ? 0u : hitTags[p],
                                                ._paletteIndex = to_U32( p ) } );
            }
        }
        boundsOut._entries.shrink_to_fit();
        boundsOut._unskinned = _unskinned;
        boundsOut._padding   = padding;

        _unskinned.reset();
    }

    BoundingBox PoseSkinBounds( const SkinBounds& bounds, const std::span<const mat4<F32>> palette ) noexcept
    {
        BoundingBox ret = bounds._unskinned;
        for ( const SkinBounds::Entry& entry : bounds._entries )
        {
            DIVIDE_ASSERT( entry._paletteIndex < palette.size() );

            BoundingBox posed;
            posed.transform( entry._box, entry._bind * palette[entry._paletteIndex] );
            ret.add( posed );
        }

        ret._min -= bounds._padding;
        ret._max += bounds._padding;
        return ret;
    }

    bool ToLocalRay( const IntersectionRay& ray, const mat4<F32>& toWorld, IntersectionRay& localOut ) noexcept
    {
        // Small models have tiny determinants, so only a zero or invalid one counts as singular
        const F32 determinant = toWorld.det();
        if ( !std::isnormal( determinant ) )
        {
            return false;
        }

        const mat4<F32> toLocal = toWorld.getInverse();

        Ray local{};
        local._origin    = float4{ toLocal * ray._origin.xyz, 1.f };
        local._direction = float4{ (toLocal * float4{ ray._direction.xyz, 0.f }).xyz, 0.f };
        localOut = GetIntersectionRay( local );
        return true;
    }

    std::optional<HitVolumeHit> IntersectHitVolumes( const SkinBounds& bounds,
                                                     const std::span<const mat4<F32>> palette,
                                                     const IntersectionRay& ray,
                                                     const float2 range ) noexcept
    {
        std::optional<HitVolumeHit> ret{};
        for ( const SkinBounds::Entry& entry : bounds._entries )
        {
            DIVIDE_ASSERT( entry._paletteIndex < palette.size() );

            IntersectionRay jointRay{};
            if ( IsEmpty( entry._hitBox ) || !ToLocalRay( ray, entry._bind * palette[entry._paletteIndex], jointRay ) )
            {
                continue;
            }

            const RayResult result = OBB{ entry._hitBox }.intersect( jointRay, range.min, range.max );
            if ( result.hit && (!ret.has_value() || result.dist < ret->_ray.dist) )
            {
                ret = HitVolumeHit{ ._ray          = result,
                                    ._tag          = entry._hitTag,
                                    ._paletteIndex = entry._paletteIndex };
            }
        }
        return ret;
    }

    float3 SkinPosition( const float3& position,
                         const vec4<U8>& boneIndices,
                         const vec4<U8>& packedWeights,
                         const std::span<const DualQuaternion> palette ) noexcept
    {
        float4 rotation{ 0.f };
        float4 dual{ 0.f };
        F32 weightSum = 0.f;

        // The shader takes the first influence's hemisphere for the others, whatever its weight
        const quatf& reference = palette[boneIndices[0] < palette.size() ? boneIndices[0] : 0u].a;
        for ( U8 i = 0u; i < 4u; ++i )
        {
            if ( packedWeights[i] == 0u || boneIndices[i] >= palette.size() )
            {
                continue;
            }

            const DualQuaternion& bone = palette[boneIndices[i]];
            // Like the GPU's normalised vertex attribute. UNORM_CHAR_TO_FLOAT divides by 256.
            const F32 weight = packedWeights[i] / 255.f;
            const F32 cosine = i == 0u ? 1.f : reference.dot( bone.a );
            const F32 signedWeight = cosine > 0.f ? weight : cosine < 0.f ? -weight : 0.f;

            rotation  += bone.a._elements * signedWeight;
            dual      += bone.b._elements * signedWeight;
            weightSum += weight;
        }
        rotation.w += weightSum < 1.f ? 1.f - weightSum : 0.f;

        const F32 norm = rotation.length();
        if ( IS_ZERO( norm ) )
        {
            return position;
        }
        const float4 r = rotation / norm;
        const float4 t = dual / norm;

        const float3 axis  = r.xyz;
        const float3 moved = t.xyz;
        const float3 rotated = position + Cross( axis, Cross( axis, position ) + position * r.w ) * 2.f;
        return rotated + (moved * r.w - axis * t.w + Cross( axis, moved )) * 2.f;
    }

    F32 DualQuaternionOvershoot( const float3& position,
                                 const vec4<U8>& boneIndices,
                                 const vec4<U8>& packedWeights,
                                 const std::span<const mat4<F32>> matrixPalette,
                                 const std::span<const DualQuaternion> dualQuaternionPalette ) noexcept
    {
        BoundingBox perJoint;
        perJoint.reset();
        for ( U8 i = 0u; i < 4u; ++i )
        {
            if ( packedWeights[i] > 0u && boneIndices[i] < matrixPalette.size() )
            {
                perJoint.add( matrixPalette[boneIndices[i]] * position );
            }
        }
        if ( IsEmpty( perJoint ) )
        {
            return 0.f;
        }

        const float3 skinned = SkinPosition( position, boneIndices, packedWeights, dualQuaternionPalette );
        F32 ret = 0.f;
        for ( U8 axis = 0u; axis < 3u; ++axis )
        {
            ret = std::max( { ret, perJoint._min[axis] - skinned[axis], skinned[axis] - perJoint._max[axis] } );
        }
        return ret;
    }

} // namespace Divide::Animation
