

#include "Headers/SubMesh.h"
#include "Headers/Mesh.h"

#include "Core/Headers/Configuration.h"
#include "Core/Headers/PlatformContext.h"

#include "Core/Resources/Headers/ResourceCache.h"
#include "Graphs/Headers/SceneGraphNode.h"
#include "Platform/Video/Headers/GFXDevice.h"
#include "Platform/Video/Headers/RenderPackage.h"
#include "Geometry/Animations/Headers/SceneAnimator.h"
#include "ECS/Components/Headers/AnimationComponent.h"

namespace Divide {

SubMesh::SubMesh( const ResourceDescriptor<SubMesh>& descriptor )
    : Object3D( descriptor, GetSceneNodeType<SubMesh>() )
    , _id( descriptor.data().y )
    , _boneCount( to_U8( std::min<U32>( descriptor.data().x, U8_MAX ) ) )
{
}

void SubMesh::postLoad(SceneGraphNode* sgn)
{
    if ( _boneCount > 0u )
    {
        AnimationComponent* const animation = sgn->get<AnimationComponent>();
        animation->setAnimator( _parentMesh->getAnimator() );
        animation->setSkinBounds( &_skinBounds );
    }

    Object3D::postLoad(sgn);
}

VertexBuffer* SubMesh::geometryBuffer()
{
    return _parentMesh->geometryBuffer();
}

bool SubMesh::hasGeometryBuffer() const noexcept
{
    return _parentMesh != nullptr && _parentMesh->hasGeometryBuffer();
}

namespace
{
    template<typename Callback>
    void ForEachAnimatedChild( SceneGraphNode& parent, const Callback& visit )
    {
        // Sibling events can run in parallel. Hold the mesh lock through the entire walk,
        // including reads of the source part's timestamp.
        const SceneGraphNode::ChildContainer& children = parent.getChildren();
        LockGuard<SharedMutex> childLock( children._lock );
        for ( U32 i = 0u; i < children._count; ++i )
        {
            SceneGraphNode& child = *children._data[i];
            if ( child.getNode().type() == SceneNodeType::TYPE_MESH )
            {
                continue;
            }

            if ( AnimationComponent* const animation = child.get<AnimationComponent>() )
            {
                visit( *animation );
            }
            ForEachAnimatedChild( child, visit );
        }
    }
}

void SubMesh::onAnimationChange( SceneGraphNode* const sgn,
                                 const U32 newIndex,
                                 const bool applyToAllSiblings,
                                 const bool playInReverse )
{
    if ( !applyToAllSiblings )
    {
        return;
    }

    SceneGraphNode* const root = AnimationComponent::CharacterRoot( sgn );
    if ( root != sgn )
    {
        ForEachAnimatedChild( *root, [newIndex, playInReverse]( AnimationComponent& partInOut )
        {
            partInOut.playInReverse( playInReverse );
            partInOut.playAnimation( newIndex );
        } );
    }
}

void SubMesh::onAnimationSync( SceneGraphNode* const sgn, const U32, const bool )
{
    AnimationComponent&   source = *sgn->get<AnimationComponent>();
    SceneGraphNode* const root   = AnimationComponent::CharacterRoot( sgn );
    if ( root == sgn )
    {
        source.resetTimers( source.parentTimeStamp() );
        return;
    }

    ForEachAnimatedChild( *root, [&source]( AnimationComponent& partInOut )
    {
        partInOut.resetTimers( source.parentTimeStamp() );
    } );
}

} //namespace Divide
