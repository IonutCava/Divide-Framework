// Copyright (c) 2026 DIVIDE-Studio

#include "Headers/Skeleton.h"

namespace Divide::Animation
{
    namespace
    {
        constexpr F32 SHEAR_TOLERANCE = 1e-3f;
        constexpr F32 MIN_AXIS_SCALE = 1e-8f;

        struct FlatNode
        {
            const Bone* _bone{ nullptr };
            size_t      _parent{ SIZE_MAX };
        };

        void Flatten( const Bone& bone, const size_t parent, vector<FlatNode>& nodesOut )
        {
            const size_t self = nodesOut.size();
            nodesOut.push_back( { &bone, parent } );
            for ( const Bone_uptr& child : bone.children() )
            {
                Flatten( *child, self, nodesOut );
            }
        }
    } // namespace

    quatf NormalizedRotation( const quatf& rotation ) noexcept
    {
        const F32 length = std::sqrt( rotation.dot( rotation ) );
        return length > EPSILON_F32 ? rotation * (1.f / length) : quatf{};
    }

    mat4<F32> ToMatrix( const JointTransform& transform ) noexcept
    {
        const float3 axisX = transform._rotation * float3( 1.f, 0.f, 0.f ) * transform._scale.x;
        const float3 axisY = transform._rotation * float3( 0.f, 1.f, 0.f ) * transform._scale.y;
        const float3 axisZ = transform._rotation * float3( 0.f, 0.f, 1.f ) * transform._scale.z;

        return mat4<F32>
        {
            axisX.x, axisX.y, axisX.z, 0.f,
            axisY.x, axisY.y, axisY.z, 0.f,
            axisZ.x, axisZ.y, axisZ.z, 0.f,
            transform._translation.x, transform._translation.y, transform._translation.z, 1.f
        };
    }

    bool DecomposeJointMatrix( const mat4<F32>& matrix, JointTransform& out ) noexcept
    {
        const float3 rows[3]
        {
            { matrix.m[0][0], matrix.m[0][1], matrix.m[0][2] },
            { matrix.m[1][0], matrix.m[1][1], matrix.m[1][2] },
            { matrix.m[2][0], matrix.m[2][1], matrix.m[2][2] }
        };

        out._translation.set( matrix.m[3][0], matrix.m[3][1], matrix.m[3][2] );
        out._scale.set( rows[0].length(), rows[1].length(), rows[2].length() );
        out._rotation.identity();

        if ( out._scale.x < MIN_AXIS_SCALE || out._scale.y < MIN_AXIS_SCALE || out._scale.z < MIN_AXIS_SCALE )
        {
            return false;
        }

        if ( Dot( Cross( rows[0], rows[1] ), rows[2] ) < 0.f )
        {
            out._scale.x = -out._scale.x;
        }

        float3 axes[3];
        for ( U8 i = 0u; i < 3u; ++i )
        {
            axes[i] = rows[i] / out._scale[i];
        }

        // Each matrix row holds one rotated basis axis, so the rotation matrix's columns are the rows.
        mat3<F32> rotation;
        for ( U8 r = 0u; r < 3u; ++r )
        {
            for ( U8 c = 0u; c < 3u; ++c )
            {
                rotation.m[r][c] = axes[c][r];
            }
        }
        out._rotation.fromMatrix( rotation );
        out._rotation = NormalizedRotation( out._rotation );

        return std::abs( Dot( axes[0], axes[1] ) ) <= SHEAR_TOLERANCE &&
               std::abs( Dot( axes[0], axes[2] ) ) <= SHEAR_TOLERANCE &&
               std::abs( Dot( axes[1], axes[2] ) ) <= SHEAR_TOLERANCE;
    }

    void CanonicalizeReflection( JointTransform& transform ) noexcept
    {
        if ( transform._scale.x >= 0.f && transform._scale.y >= 0.f && transform._scale.z >= 0.f )
        {
            return;
        }

        JointTransform canonical;
        if ( DecomposeJointMatrix( ToMatrix( transform ), canonical ) )
        {
            transform = canonical;
        }
    }

    JointIndex Skeleton::findJoint( const U64 nameHash ) const noexcept
    {
        for ( size_t i = 0u; i < _nameHashes.size(); ++i )
        {
            if ( _nameHashes[i] == nameHash )
            {
                return to_U16( i );
            }
        }

        return INVALID_JOINT;
    }

    void Skeleton::clear() noexcept
    {
        _inverseBind.clear();
        _bindPose.clear();
        _names.clear();
        _nameHashes.clear();
        _parents.clear();
        _paletteJoints.clear();
    }

    bool BuildSkeleton( const Bone& root, const std::span<const U64> animatedNameHashes, Skeleton& out, SkeletonBuildStats& statsOut )
    {
        out.clear();
        statsOut = {};

        vector<FlatNode> nodes;
        nodes.reserve( root.hierarchyDepth() + 1u );
        Flatten( root, SIZE_MAX, nodes );
        statsOut._sourceNodeCount = nodes.size();

        vector<bool> keep( nodes.size(), false );
        U8 maxBoneID = 0u;
        bool hasSkinnedNode = false;
        for ( size_t i = 0u; i < nodes.size(); ++i )
        {
            const Bone& bone = *nodes[i]._bone;
            const bool skinned = bone._boneID != Bone::INVALID_BONE_IDX;
            if ( skinned )
            {
                hasSkinnedNode = true;
                maxBoneID = std::max( maxBoneID, bone._boneID );
            }

            keep[i] = skinned || std::find( animatedNameHashes.begin(), animatedNameHashes.end(), bone.nameHash() ) != animatedNameHashes.end();
        }

        for ( size_t i = nodes.size(); i-- > 0u; )
        {
            if ( keep[i] && nodes[i]._parent != SIZE_MAX )
            {
                keep[nodes[i]._parent] = true;
            }
        }

        size_t keptCount = 0u;
        for ( const bool kept : keep )
        {
            keptCount += kept ? 1u : 0u;
        }

        if ( keptCount == 0u || keptCount >= INVALID_JOINT )
        {
            return false;
        }

        out._parents.reserve( keptCount );
        out._nameHashes.reserve( keptCount );
        out._names.reserve( keptCount );
        out._bindPose.reserve( keptCount );

        const size_t paletteSize = hasSkinnedNode ? maxBoneID + 1u : 0u;
        out._paletteJoints.resize( paletteSize, INVALID_JOINT );
        out._inverseBind.resize( paletteSize, MAT4_IDENTITY );

        vector<JointIndex> nodeToJoint( nodes.size(), INVALID_JOINT );
        for ( size_t i = 0u; i < nodes.size(); ++i )
        {
            if ( !keep[i] )
            {
                continue;
            }

            const Bone& bone = *nodes[i]._bone;
            const JointIndex joint = to_U16( out._parents.size() );
            nodeToJoint[i] = joint;

            out._parents.push_back( nodes[i]._parent == SIZE_MAX ? INVALID_JOINT : nodeToJoint[nodes[i]._parent] );
            out._nameHashes.push_back( bone.nameHash() );
            out._names.push_back( bone.name() );

            JointTransform& bind = out._bindPose.emplace_back();
            if ( !DecomposeJointMatrix( bone._localTransform, bind ) )
            {
                ++statsOut._shearedJointCount;
            }

            if ( bone._boneID != Bone::INVALID_BONE_IDX )
            {
                out._paletteJoints[bone._boneID] = joint;
                out._inverseBind[bone._boneID] = bone._offsetMatrix;
            }
        }

        return true;
    }

} // namespace Divide::Animation
