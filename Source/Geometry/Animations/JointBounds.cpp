// Copyright (c) 2026 DIVIDE-Studio

#include "Headers/JointBounds.h"
#include "Utility/Headers/XMLNode.h"

namespace Divide::Animation
{
    namespace
    {
        [[nodiscard]] BoundingBox EmptyBox() noexcept
        {
            BoundingBox ret;
            ret.reset();
            return ret;
        }
    } // namespace

    bool IsEmpty( const BoundingBox& box ) noexcept
    {
        return box._min.x > box._max.x || box._min.y > box._max.y || box._min.z > box._max.z;
    }

    size_t JointBounds::hitVolumeCount() const noexcept
    {
        size_t ret = 0u;
        for ( const BoundingBox& box : _hit )
        {
            ret += IsEmpty( box ) ? 0u : 1u;
        }
        return ret;
    }

    size_t JointBounds::byteSize() const noexcept
    {
        return _cull.size() * sizeof( BoundingBox ) + _hit.size() * sizeof( BoundingBox ) + _hitTags.size() * sizeof( U64 );
    }

    JointBoundsBuilder::JointBoundsBuilder( const std::span<const mat4<F32>> inverseBind )
        : _inverseBind( inverseBind )
        , _cull( inverseBind.size(), EmptyBox() )
        , _hit( inverseBind.size(), EmptyBox() )
    {
    }

    void JointBoundsBuilder::add( const float3& position, const vec4<U8>& boneIndices, const vec4<U8>& packedWeights ) noexcept
    {
        U8 dominant = Bone::INVALID_BONE_IDX;
        U8 dominantWeight = 0u;
        for ( U8 i = 0u; i < 4u; ++i )
        {
            const U8 weight = packedWeights[i];
            const U8 entry = boneIndices[i];
            if ( weight == 0u || entry >= _cull.size() )
            {
                continue;
            }

            _cull[entry].add( _inverseBind[entry] * position );
            if ( weight > dominantWeight || (weight == dominantWeight && entry < dominant) )
            {
                dominant = entry;
                dominantWeight = weight;
            }
        }

        if ( dominant == Bone::INVALID_BONE_IDX )
        {
            ++_unweightedVertexCount;
            return;
        }

        _hit[dominant].add( _inverseBind[dominant] * position );
    }

    void JointBoundsBuilder::finish( JointBounds& out )
    {
        out._cull = MOV( _cull );
        out._hit = MOV( _hit );
        out._hitTags.assign( out._cull.size(), 0u );
        out._unweightedVertexCount = _unweightedVertexCount;

        _cull.assign( _inverseBind.size(), EmptyBox() );
        _hit.assign( _inverseBind.size(), EmptyBox() );
        _unweightedVertexCount = 0u;
    }

    void PoseBounds( const Skeleton& skeleton, const JointBounds& bounds, const std::span<const mat4<F32>> model, BoundingBox& boundsOut ) noexcept
    {
        DIVIDE_ASSERT( model.size() == skeleton.jointCount() && bounds._cull.size() == skeleton.paletteSize() );

        boundsOut.reset();
        const std::span<const JointIndex> paletteJoints = skeleton.paletteJoints();
        for ( size_t p = 0u; p < bounds._cull.size(); ++p )
        {
            const JointIndex joint = paletteJoints[p];
            if ( joint == INVALID_JOINT || IsEmpty( bounds._cull[p] ) )
            {
                continue;
            }

            BoundingBox posed;
            posed.transform( bounds._cull[p], model[joint] );
            boundsOut.add( posed );
        }
    }

    HitVolumeTagReport ResolveHitVolumeTags( const Skeleton& skeleton, const HitVolumeTable& table, JointBounds& bounds )
    {
        DIVIDE_ASSERT( bounds._hitTags.size() == skeleton.paletteSize() && bounds._hit.size() == skeleton.paletteSize() );

        HitVolumeTagReport report;
        const std::span<const JointIndex> paletteJoints = skeleton.paletteJoints();
        vector<U64> jointTags( skeleton.jointCount(), table._defaultTag.empty() ? 0u : _ID( table._defaultTag.c_str() ) );
        for ( const HitVolumeTable::Entry& entry : table._entries )
        {
            const JointIndex joint = skeleton.findJoint( _ID( entry._bone.c_str() ) );
            if ( joint == INVALID_JOINT )
            {
                report._unknownBones.push_back( entry._bone );
                continue;
            }

            bool hasHitVolume = false;
            for ( size_t p = 0u; p < paletteJoints.size() && !hasHitVolume; ++p )
            {
                hasHitVolume = paletteJoints[p] == joint && !IsEmpty( bounds._hit[p] );
            }
            if ( !hasHitVolume )
            {
                report._bonesWithoutHitVolume.push_back( entry._bone );
            }

            jointTags[joint] = entry._tag.empty() ? 0u : _ID( entry._tag.c_str() );
        }

        for ( size_t p = 0u; p < bounds._hitTags.size(); ++p )
        {
            bounds._hitTags[p] = paletteJoints[p] == INVALID_JOINT ? 0u : jointTags[paletteJoints[p]];
        }

        return report;
    }

    U32 ReadHitVolumeTable( const XML::Node& importSettings, HitVolumeTable& tableOut )
    {
        tableOut = {};
        const XML::Node hitVolumes = importSettings.child( "hitVolumes" );
        if ( !hitVolumes )
        {
            return 0u;
        }

        const std::string_view defaultTag = hitVolumes.attribute( "default" ).value_or( "" );
        tableOut._defaultTag = string( defaultTag.data(), defaultTag.size() );

        U32 namelessEntries = 0u;
        for ( const XML::Node entry : hitVolumes.children( "bone" ) )
        {
            const std::string_view bone = entry.attribute( "name" ).value_or( "" );
            if ( bone.empty() )
            {
                ++namelessEntries;
                continue;
            }

            const std::string_view tag = entry.attribute( "tag" ).value_or( "" );
            tableOut._entries.push_back(
            {
                ._bone = string( bone.data(), bone.size() ),
                ._tag = string( tag.data(), tag.size() )
            } );
        }

        return namelessEntries;
    }

} // namespace Divide::Animation
