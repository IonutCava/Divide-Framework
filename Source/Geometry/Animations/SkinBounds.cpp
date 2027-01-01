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

        void Inflate( BoundingBox& boxInOut, const F32 distance ) noexcept
        {
            boxInOut._min -= distance;
            boxInOut._max += distance;
        }

        /// Where one joint can be in model space
        struct JointReach
        {
            mat4<F32> _model{ MAT4_IDENTITY }; ///< Model transform for a fixed joint
            BoundingBox _positions{};          ///< All possible positions of the joint
            F32 _scale{ 1.f };                 ///< Maximum scale through the parent chain
            bool _isFixed{ false };
        };

        [[nodiscard]] F32 LargestComponent( const float3& value ) noexcept
        {
            return std::max( { std::abs( value.x ), std::abs( value.y ), std::abs( value.z ) } );
        }

        /// Distance from the origin to the farthest corner
        [[nodiscard]] F32 FarthestDistance( const BoundingBox& box ) noexcept
        {
            return float3{ std::max( std::abs( box._min.x ), std::abs( box._max.x ) ),
                           std::max( std::abs( box._min.y ), std::abs( box._max.y ) ),
                           std::max( std::abs( box._min.z ), std::abs( box._max.z ) ) }.length();
        }

        /// Blends keep a translation inside the box around the blended ones and never scale more than the largest of them, but they
        /// can turn a joint any way
        [[nodiscard]] vector<JointReach> MeasureReach( const Skeleton& skeleton, const std::span<const AnimationClip> clips )
        {
            const std::span<const JointTransform> bindPose = skeleton.bindPose();
            const std::span<const JointIndex> parents      = skeleton.parents();

            vector<JointReach> ret( skeleton.jointCount() );
            for ( size_t joint = 0u; joint < ret.size(); ++joint )
            {
                const JointTransform& bind = bindPose[joint];
                BoundingBox translations;
                translations.reset();
                translations.add( bind._translation );
                F32 scale     = LargestComponent( bind._scale );
                bool turns    = false;
                bool isScaled = false;
                for ( const AnimationClip& clip : clips )
                {
                    for ( U32 sample = 0u; sample < clip.sampleCount(); ++sample )
                    {
                        const JointTransform& transform = clip.sample( sample )[joint];
                        translations.add( transform._translation );
                        scale    = std::max( scale, LargestComponent( transform._scale ) );
                        turns    = turns || transform._rotation._elements != bind._rotation._elements;
                        isScaled = isScaled || transform._scale != bind._scale;
                    }
                }

                JointReach& reach              = ret[joint];
                const JointReach* const parent = parents[joint] != INVALID_JOINT ? &ret[parents[joint]] : nullptr;
                const bool isParentFixed       = parent == nullptr || parent->_isFixed;
                reach._scale   = parent != nullptr ? parent->_scale * scale : scale;
                reach._isFixed = isParentFixed && !turns && !isScaled && translations._min == translations._max;
                reach._model   = parent != nullptr ? ToMatrix( bind ) * parent->_model : ToMatrix( bind );
                if ( isParentFixed )
                {
                    reach._positions.transform( translations, parent != nullptr ? parent->_model : MAT4_IDENTITY );
                }
                else
                {
                    reach._positions = parent->_positions;
                    Inflate( reach._positions, parent->_scale * FarthestDistance( translations ) );
                }
            }
            return ret;
        }

        /// Upper limits for a point while a blend weight goes from 0 to 1. The rates are per unit of weight.
        struct PointMotion
        {
            F32 _distance{ 0.f }; ///< From the origin
            F32 _speed{ 0.f };
            F32 _acceleration{ 0.f };
        };

        /// From a joint's space to its parent's, while the joint blends between two transforms
        [[nodiscard]] PointMotion ThroughJoint( const PointMotion& point, const JointTransform& from, const JointTransform& to ) noexcept
        {
            const F32 scale        = std::max( LargestComponent( from._scale ), LargestComponent( to._scale ) );
            const F32 scaleSpeed   = LargestComponent( to._scale - from._scale );
            const F32 distance     = scale * point._distance;
            const F32 speed        = scale * point._speed + scaleSpeed * point._distance;
            const F32 acceleration = scale * point._acceleration + 2.f * scaleSpeed * point._speed;

            // A normalised lerp turns fastest halfway, at four times the tangent of a quarter of the whole angle
            const float4 start  = from._rotation._elements;
            const float4 end    = to._rotation._elements * (from._rotation.dot( to._rotation ) < 0.f ? -1.f : 1.f);
            const F32 turnSpeed = 4.f * (end - start).length() / (end + start).length();

            return
            {
                ._distance     = distance + std::max( from._translation.length(), to._translation.length() ),
                ._speed        = speed + turnSpeed * distance + (to._translation - from._translation).length(),
                ._acceleration = acceleration + 2.f * turnSpeed * speed + turnSpeed * turnSpeed * distance
            };
        }
    } // namespace

    bool SkinBounds::hasHitVolumes() const noexcept
    {
        return std::any_of( _entries.begin(), _entries.end(), []( const Entry& entry )
        {
            return !IsEmpty( entry._hitBox );
        } );
    }

    SkinBoundsBuilder::SkinBoundsBuilder( const std::span<const mat4<F32>> inverseBind )
        : _inverseBind( InvertibleOrIdentity( inverseBind ) )
        , _bind( Inverses( _inverseBind ) )
        , _joints( std::span<const mat4<F32>>{ _inverseBind.data(), _inverseBind.size() } )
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

        _unskinned.add( position );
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
        boundsOut._clipBounds.clear();
        boundsOut._blendBounds.reset();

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

        Inflate( ret, bounds._padding );
        return ret;
    }

    BoundingBox TweenSkinBounds( const SkinBounds& bounds,
                                 const Skeleton& skeleton,
                                 const SkinnedPose& from,
                                 const SkinnedPose& to ) noexcept
    {
        const std::span<const JointIndex> parents       = skeleton.parents();
        const std::span<const JointIndex> paletteJoints = skeleton.paletteJoints();
        const std::span<const mat4<F32>> inverseBind    = skeleton.inverseBind();
        DIVIDE_ASSERT( from._local.size() == parents.size() && to._local.size() == parents.size() );

        BoundingBox ret = bounds._unskinned;
        for ( const SkinBounds::Entry& entry : bounds._entries )
        {
            const U32 palette = entry._paletteIndex;
            DIVIDE_ASSERT( palette < from._palette.size() && palette < to._palette.size() );

            BoundingBox inJoint, box, last;
            inJoint.transform( entry._box, entry._bind * inverseBind[palette] );
            box.transform( entry._box, entry._bind * from._palette[palette] );
            last.transform( entry._box, entry._bind * to._palette[palette] );
            box.add( last );

            PointMotion motion{ ._distance = FarthestDistance( inJoint ) };
            for ( JointIndex joint = paletteJoints[palette]; joint != INVALID_JOINT; joint = parents[joint] )
            {
                motion = ThroughJoint( motion, from._local[joint], to._local[joint] );
            }
            // A path strays from the straight line between its ends by at most an eighth of its largest acceleration
            Inflate( box, motion._acceleration / 8.f );
            ret.add( box );
        }

        Inflate( ret, bounds._padding );
        return ret;
    }

    BoundingBox ClipSkinBounds( const SkinBounds& bounds, const Skeleton& skeleton, const AnimationClip& clip )
    {
        // Rotating limbs can reach an extreme anywhere between consecutive samples.
        return BlendSkinBounds( bounds, skeleton, { &clip, 1u } );
    }

    BoundingBox BlendSkinBounds( const SkinBounds& bounds, const Skeleton& skeleton, const std::span<const AnimationClip> clips )
    {
        const vector<JointReach> joints               = MeasureReach( skeleton, clips );
        const std::span<const JointIndex> paletteJoints = skeleton.paletteJoints();
        const std::span<const mat4<F32>> inverseBind    = skeleton.inverseBind();

        BoundingBox ret = bounds._unskinned;
        for ( const SkinBounds::Entry& entry : bounds._entries )
        {
            const JointIndex joint = paletteJoints[entry._paletteIndex];
            BoundingBox box;
            if ( joint == INVALID_JOINT )
            {
                box.transform( entry._box, entry._bind );
            }
            else if ( joints[joint]._isFixed )
            {
                box.transform( entry._box, entry._bind * inverseBind[entry._paletteIndex] * joints[joint]._model );
            }
            else
            {
                BoundingBox inJoint;
                inJoint.transform( entry._box, entry._bind * inverseBind[entry._paletteIndex] );
                box = joints[joint]._positions;
                Inflate( box, joints[joint]._scale * FarthestDistance( inJoint ) );
            }
            ret.add( box );
        }
        Inflate( ret, bounds._padding );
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
