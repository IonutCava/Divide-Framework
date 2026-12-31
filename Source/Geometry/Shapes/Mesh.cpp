// Copyright (c) 2026 DIVIDE-Studio
// Copyright (c) 2009-2026 Ionut Cava

#include "Headers/Mesh.h"
#include "Headers/SubMesh.h"

#include "Core/Headers/ByteBuffer.h"
#include "Managers/Headers/ProjectManager.h"
#include "Core/Resources/Headers/ResourceCache.h"
#include "ECS/Components/Headers/RenderingComponent.h"
#include "ECS/Components/Headers/RigidBodyComponent.h"
#include "ECS/Components/Headers/TransformComponent.h"
#include "Geometry/Material/Headers/Material.h"
#include "Geometry/Importer/Headers/MeshImporter.h"

namespace Divide {

string TransformNodeName( const MeshNodeData& parent, const size_t childIndex )
{
    DIVIDE_ASSERT( childIndex < parent._children.size() );

    const MeshNodeData& child = parent._children[childIndex];
    if ( !child._name.empty() )
    {
        return child._name;
    }

    return Util::StringFormat<string>( "{}_{}", parent._name, childIndex );
}

mat4<F32> ModelNodeTransform( const MeshNodeData& rootNode, const SceneAnimator* animator )
{
    if ( animator == nullptr )
    {
        return rootNode._transform;
    }

    return animator->rootBindTransform().getInverse() * rootNode._transform;
}

mat4<F32> ModelChildTransform( const mat4<F32>& transform, const bool hasSkinnedMesh, mat4<F32>& rigidTransformInOut )
{
    const mat4<F32> rigidTransform = transform * rigidTransformInOut;
    if ( !hasSkinnedMesh )
    {
        rigidTransformInOut = MAT4_IDENTITY;
        return rigidTransform;
    }

    // Nothing below a node scaled to zero is visible, and its transform has no inverse
    rigidTransformInOut = transform.det() == 0.f ? MAT4_IDENTITY : rigidTransform * transform.getInverse();
    return transform;
}

Mesh::Mesh(const ResourceDescriptor<Mesh>& descriptor )
    : Object3D(descriptor, GetSceneNodeType<Mesh>() )
{
    setBounds(_boundingBox);
}

void Mesh::addSubMesh(const Handle<SubMesh> subMesh, const U32 index)
{
    _subMeshList.emplace_back(MeshData{ subMesh, index });
}

void Mesh::setNodeData(const MeshNodeData& nodeStructure)
{
    _nodeStructure = nodeStructure;
}

void Mesh::setMaterialTemplate( const Handle<Material> material, const AttributeMap& geometryAttributes )
{
    Object3D::setMaterialTemplate( material, geometryAttributes );

    for (const Mesh::MeshData& subMesh : _subMeshList)
    {
        SubMesh* node = Get( subMesh._mesh );
        const Handle<Material> subMeshMaterial = material != INVALID_HANDLE<Material> &&
                                                node->getMaterialTemplate() != material
            ? GetResourceRef( material )
            : material;
        node->setMaterialTemplate( subMeshMaterial, geometryAttributes );
    }
}

void Mesh::buildDrawCommands( SceneGraphNode* sgn, GenericDrawCommandContainer& cmdsOut )
{
    // The mesh owns the shared geometry buffer but is only a container: its submeshes draw, so skip Object3D's draw command
    SceneNode::buildDrawCommands( sgn, cmdsOut );
}

void Mesh::setAnimationCount( const size_t animationCount, const bool useDualQuaternions)
{
    _animationCount = animationCount;
    if ( _animationCount == 0 && _animator != nullptr)
    {
        _animator.reset();
    }
    else if ( _animationCount > 0u && _animator == nullptr)
    {
        _animator = std::make_unique<SceneAnimator>(useDualQuaternions);
    }
}

SceneAnimator* Mesh::getAnimator() const noexcept
{
    return _animator.get();
}

bool Mesh::hasSkinnedMesh( const MeshNodeData& node ) const
{
    const auto isSkinned = [this]( const U32 meshIndex )
    {
        return Get( _subMeshList[meshIndex]._mesh )->boneCount() > 0u;
    };
    const auto isChildSkinned = [this]( const MeshNodeData& child )
    {
        return hasSkinnedMesh( child );
    };
    return std::ranges::any_of( node._meshIndices, isSkinned ) || std::ranges::any_of( node._children, isChildSkinned );
}

SceneGraphNode* Mesh::addSubMeshNode( SceneGraphNode* rootMeshNode, SceneGraphNode* parentNode, const U32 meshIndex, const mat4<F32>& rigidTransform )
{
    constexpr U32 normalMask = to_base(ComponentType::NAVIGATION) |
                               to_base(ComponentType::TRANSFORM) |
                               to_base(ComponentType::BOUNDS) |
                               to_base(ComponentType::RENDERING) |
                               to_base(ComponentType::RIGID_BODY) |
                               to_base(ComponentType::NAVIGATION);

    constexpr U32 skinnedMask = to_base(ComponentType::ANIMATION) |
                                to_base(ComponentType::INVERSE_KINEMATICS) |
                                to_base(ComponentType::RAGDOLL);

    DIVIDE_ASSERT(meshIndex < _subMeshList.size());

    const MeshData& meshData = _subMeshList[meshIndex];
    DIVIDE_ASSERT(meshData._index == meshIndex);
    SubMesh* subMesh = Get( meshData._mesh );
    
    SceneGraphNodeDescriptor subMeshDescriptor;
    subMeshDescriptor._usageContext = rootMeshNode->usageContext();
    subMeshDescriptor._instanceCount = rootMeshNode->instanceCount();
    subMeshDescriptor._nodeHandle = FromSharedHandle( meshData._mesh );
    subMeshDescriptor._componentMask = normalMask;
    subMeshDescriptor._persistOnReset = true;

    if (rootMeshNode->HasComponents(ComponentType::SELECTION))
    {
        subMeshDescriptor._componentMask |= to_base(ComponentType::SELECTION);
    }

    if ( subMesh->boneCount() > 0u )
    {
        subMeshDescriptor._componentMask |= skinnedMask;
    }

    Util::StringFormatTo( subMeshDescriptor._name, "{}_{}", rootMeshNode->name().c_str(), meshIndex );

    SceneGraphNode* subMeshNode = parentNode->addChildNode(subMeshDescriptor);
    subMeshNode->get<TransformComponent>()->setTransforms( subMesh->boneCount() > 0u ? MAT4_IDENTITY : rigidTransform );
    return subMeshNode;
}

void Mesh::processNode( SceneGraphNode* rootMeshNode, SceneGraphNode* parentNode, const MeshNodeData& node, const mat4<F32>& rigidTransform )
{
    for (const U32 idx : node._meshIndices)
    {
        addSubMeshNode( rootMeshNode, parentNode, idx, rigidTransform );
    }

    if (!node._children.empty())
    {
        for (size_t childIndex = 0u; childIndex < node._children.size(); ++childIndex)
        {
            const MeshNodeData& it = node._children[childIndex];
            const string childName = TransformNodeName( node, childIndex );
            const Handle<TransformNode> transformHandle = CreateResource(ResourceDescriptor<TransformNode>{ childName + "_transform" });
            SceneGraphNodeDescriptor tempNodeDescriptor
            {
                ._name = childName.c_str(),
                ._instanceCount = parentNode->instanceCount(),
                ._nodeHandle = FromHandle(transformHandle),
                ._componentMask = to_base(ComponentType::TRANSFORM) |
                                  to_base(ComponentType::NETWORKING),
                ._usageContext = parentNode->usageContext(),
                ._generated = true
            };

            SceneGraphNode* targetSGN = parentNode;
            targetSGN = parentNode->addChildNode(tempNodeDescriptor);

            const bool isSkinned = _animator != nullptr && hasSkinnedMesh( it );
            mat4<F32> childRigidTransform = rigidTransform;
            targetSGN->get<TransformComponent>()->setTransforms( ModelChildTransform( it._transform, isSkinned, childRigidTransform ) );

            processNode( rootMeshNode, targetSGN, it, childRigidTransform );
        }
    }
}

/// After we loaded our mesh, we need to add submeshes as children nodes
void Mesh::postLoad(SceneGraphNode* sgn)
{
    sgn->get<TransformComponent>()->setTransforms( ModelNodeTransform( _nodeStructure, _animator.get() ) );
    processNode( sgn, sgn, _nodeStructure, _animator != nullptr ? _animator->rootBindTransform() : MAT4_IDENTITY );

    if (_animator)
    {
        // Several scene graph nodes, possibly on different loader threads, can share one mesh
        std::call_once( _animationSetupFlag, [this, &pContext = sgn->context()]()
        {
            Attorney::SceneAnimatorMeshImporter::buildBuffers(*_animator, pContext.gfx() );

            registerEditorComponent( pContext );
            DIVIDE_ASSERT( _editorComponent != nullptr );

            EditorComponentField playAnimationsField = {};
            playAnimationsField._name = "Toogle Animation Playback";
            playAnimationsField._data = &_playAnimationsOverride;
            playAnimationsField._type = EditorComponentFieldType::SWITCH_TYPE;
            playAnimationsField._basicType = PushConstantType::BOOL;
            playAnimationsField._readOnly = false;
            _editorComponent->registerField( MOV( playAnimationsField ) );
        });
    }

    Object3D::postLoad(sgn);
}

bool Mesh::postLoad()
{
    return Object3D::postLoad();
}

bool Mesh::load( PlatformContext& context )
{
    if ( MeshImporter::loadMesh( context, this ) )
    {
        return Object3D::load(context);
    }

    return false;
}

bool Mesh::unload()
{
    for ( Mesh::MeshData& subMesh : _subMeshList )
    {
        DestroyResource(subMesh._mesh);
    }
    _subMeshList.clear();
    return Object3D::unload();
}

bool MeshNodeData::serialize(ByteBuffer& dataOut) const {
    dataOut << _transform;
    dataOut << _meshIndices;
    dataOut << to_U32(_children.size());
    for (const MeshNodeData& child : _children)
    {
        child.serialize(dataOut);
    }
    dataOut << _name;
    return true;
}

bool MeshNodeData::deserialize(ByteBuffer& dataIn) {
    dataIn >> _transform;
    dataIn >> _meshIndices;
    U32 childCount = 0u;
    dataIn >> childCount;
    _children.resize(childCount);
    for (MeshNodeData& child : _children)
    {
        child.deserialize(dataIn);
    }
    dataIn >> _name;
    return true;
}

}; //namespace Divide
