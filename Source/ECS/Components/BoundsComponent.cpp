// Copyright (c) 2026 DIVIDE-Studio

#include "Headers/BoundsComponent.h"
#include "Headers/RenderingComponent.h"
#include "Headers/TransformComponent.h"

#include "Graphs/Headers/SceneNode.h"
#include "Graphs/Headers/SceneGraph.h"
#include "Graphs/Headers/SceneGraphNode.h"

namespace Divide {

DVD_INSTANTIATE_SGN_COMPONENT_NODE_OPS(BoundsComponent);

BoundsComponent::BoundsComponent(SceneGraphNode* sgn, PlatformContext& context)
    : BaseComponentType<BoundsComponent, ComponentType::BOUNDS>(sgn, context)
{
    _refBoundingBox.set(sgn->getNode().getBounds());
    _containsWorldSpaceBounds = sgn->getNode().boundsInWorldSpace();

    _boundingBox.set(_refBoundingBox);
    _boundingSphere.fromBoundingBox(_boundingBox);

    _boundsUpdate.markDirty(to_base(TransformType::ALL));

    EditorComponentField bbField = {};
    bbField._name = "Bounding Box";
    bbField._data = &_boundingBox;
    bbField._type = EditorComponentFieldType::BOUNDING_BOX;
    bbField._readOnly = true;
    bbField._serialise = false;
    _editorComponent.registerField(MOV(bbField));

    EditorComponentField rbbField = {};
    rbbField._name = "Ref Bounding Box";
    rbbField._data = &_refBoundingBox;
    rbbField._type = EditorComponentFieldType::BOUNDING_BOX;
    rbbField._readOnly = true;
    rbbField._serialise = false;
    _editorComponent.registerField(MOV(rbbField));

    EditorComponentField bsField = {};
    bsField._name = "Bounding Sphere";
    bsField._data = &_boundingSphere;
    bsField._type = EditorComponentFieldType::BOUNDING_SPHERE;
    bsField._readOnly = true;
    bsField._serialise = false;
    _editorComponent.registerField(MOV(bsField));

    EditorComponentField obsField = {};
    obsField._name = "Oriented Bouding Box";
    obsField._dataGetter = [this](void* dataOut, [[maybe_unused]] void* user_data) { *static_cast<OBB*>(dataOut) = getOBB(); };
    obsField._type = EditorComponentFieldType::ORIENTED_BOUNDING_BOX;
    obsField._readOnly = true;
    obsField._serialise = false;
    _editorComponent.registerField(MOV(obsField));

    EditorComponentField vbbField = {};
    vbbField._name = "Show AABB";
    vbbField._dataGetter = [this](void* dataOut, [[maybe_unused]] void* user_data) { *static_cast<bool*>(dataOut) = _showAABB; };
    vbbField._dataSetter = [this](const void* data, [[maybe_unused]] void* user_data) { showAABB(*static_cast<const bool*>(data)); };
    vbbField._type = EditorComponentFieldType::SWITCH_TYPE;
    vbbField._basicType = PushConstantType::BOOL;
    vbbField._readOnly = false;

    _editorComponent.registerField(MOV(vbbField));

    EditorComponentField vobbField = {};
    vobbField._name = "Show OBB";
    vobbField._dataGetter = [this](void* dataOut, [[maybe_unused]] void* user_data) { *static_cast<bool*>(dataOut) = _showOBB; };
    vobbField._dataSetter = [this](const void* data, [[maybe_unused]] void* user_data) { showOBB(*static_cast<const bool*>(data)); };
    vobbField._type = EditorComponentFieldType::SWITCH_TYPE;
    vobbField._basicType = PushConstantType::BOOL;
    vobbField._readOnly = false;

    _editorComponent.registerField(MOV(vobbField));

    EditorComponentField vbsField = {};
    vbsField._name = "Show Bounding Sphere";
    vbsField._dataGetter = [this](void* dataOut, [[maybe_unused]] void* user_data) { *static_cast<bool*>(dataOut) = _showBS; };
    vbsField._dataSetter = [this](const void* data, [[maybe_unused]] void* user_data) { showBS(*static_cast<const bool*>(data)); };
    vbsField._type = EditorComponentFieldType::SWITCH_TYPE;
    vbsField._basicType = PushConstantType::BOOL;
    vbsField._readOnly = false;
    _editorComponent.registerField(MOV(vbsField));

    EditorComponentField recomputeBoundsField = {};
    recomputeBoundsField._name = "Recompute Bounds";
    recomputeBoundsField._range = { to_F32(recomputeBoundsField._name.length()) * 10, 20.0f };//dimensions
    recomputeBoundsField._type = EditorComponentFieldType::BUTTON;
    recomputeBoundsField._readOnly = false;
    _editorComponent.registerField(MOV(recomputeBoundsField));

    _editorComponent.onChangedCbk([this](const std::string_view field)
    {
        if (field == "Recompute Bounds")
        {
            flagBoundingBoxDirty(to_base(TransformType::ALL), true);
        }
    });
}

BoundsComponent::~BoundsComponent()
{
    if (_parentSGN != nullptr && _parentSGN->sceneGraph() != nullptr)
    {
        Attorney::SceneGraphBoundsComponent::onNodeCollisionSubtreeRemoved(_parentSGN->sceneGraph(), *_parentSGN);
    }
}

void BoundsComponent::collisionsEnabled(const bool enabled)
{
    if (_collisionsEnabled != enabled)
    {
        _collisionsEnabled = enabled;
        if (_parentSGN != nullptr && _parentSGN->sceneGraph() != nullptr)
        {
            Attorney::SceneGraphBoundsComponent::onNodeCollisionStateChanged(_parentSGN->sceneGraph(), *_parentSGN);
        }
    }
}

void BoundsComponent::flagBoundingBoxDirty(const U32 transformMask, const bool recursive) {
    PROFILE_SCOPE_AUTO( Profiler::Category::Scene );

    _boundsUpdate.markDirty(transformMask);
    _obbCache.invalidate();

    if (recursive)
    {
        const SceneGraphNode* parent = _parentSGN->parent();
        // We stop if the parent sgn doesn't have a bounds component.
        if (parent != nullptr && parent->HasComponents(ComponentType::BOUNDS))
        {
            parent->get<BoundsComponent>()->flagBoundingBoxDirty(transformMask, true);
        }
    }
}

bool BoundsComponent::boundsInWorldSpace() const noexcept
{
    return _boundsOverride.active() ? _boundsOverride.space() == BoundsSpace::WORLD
                                    : _parentSGN->getNode().boundsInWorldSpace();
}

void BoundsComponent::setRefBoundingBox(const BoundingBox& nodeBounds) noexcept
{
    // All the parents should already be dirty thanks to the bounds system
    _refBoundingBox.set(_boundsOverride.apply(nodeBounds));
    _containsWorldSpaceBounds = boundsInWorldSpace();
    _boundsUpdate.markDirty(to_base(TransformType::ALL));
    _obbCache.invalidate();
}

void BoundsComponent::updateBoundingBoxTransform()
{
    PROFILE_SCOPE_AUTO( Profiler::Category::Scene );

    if (_boundsUpdate.consumeDirty())
    {
        const bool worldSpace = boundsInWorldSpace();
        const mat4<F32>& worldMatrix = worldSpace ? MAT4_IDENTITY : _parentSGN->get<TransformComponent>()->getWorldMatrix();
        _boundsUpdate.update(_boundingBox, _refBoundingBox, worldSpace, worldMatrix);
        _rebuildChildBounds = true;
        _obbCache.invalidate();
    }
}

void BoundsComponent::appendChildRefBBs()
{
    PROFILE_SCOPE_AUTO( Profiler::Category::Scene );

    const SceneGraphNode::ChildContainer& children = _parentSGN->getChildren();
    SharedLock<SharedMutex> r_lock(children._lock);
    const U32 childCount = children._count;

    for (U32 i = 0u; i < childCount; ++i)
    {
        if (children._data[i]->HasComponents(ComponentType::BOUNDS))
        {
            BoundsComponent* const bComp = children._data[i]->get<BoundsComponent>();
            bComp->appendChildRefBBs();
            addChildRefBB( *bComp );
        }
    }
    _obbCache.invalidate();
}

void BoundsComponent::addChildRefBB( const BoundsComponent& child ) noexcept
{
    _containsWorldSpaceBounds |= child._containsWorldSpaceBounds;
    if ( !boundsInWorldSpace() && !child.boundsInWorldSpace() )
    {
        _refBoundingBox.add( child._refBoundingBox );
    }
}

void BoundsComponent::refreshStaleRefBB()
{
    PROFILE_SCOPE_AUTO( Profiler::Category::Scene );

    RefreshStaleBounds( *this,
        []( BoundsComponent& comp )
        {
            return std::exchange( comp._refBoundsStale, false );
        },
        []( BoundsComponent& comp )
        {
            comp.setRefBoundingBox( comp._parentSGN->getNode().getBounds() );
        },
        []( BoundsComponent& comp, const auto& visit )
        {
            const SceneGraphNode::ChildContainer& children = comp._parentSGN->getChildren();
            SharedLock<SharedMutex> r_lock( children._lock );
            for ( U32 i = 0u; i < children._count; ++i )
            {
                if ( children._data[i]->HasComponents( ComponentType::BOUNDS ) )
                {
                    visit( *children._data[i]->get<BoundsComponent>() );
                }
            }
        },
        []( BoundsComponent& comp, const BoundsComponent& child )
        {
            comp.addChildRefBB( child );
        } );
}

void BoundsComponent::appendChildBBs()
{
    PROFILE_SCOPE_AUTO( Profiler::Category::Scene );

    if (!_rebuildChildBounds)
    {
        return;
    }
    _rebuildChildBounds = false;

    const SceneGraphNode::ChildContainer& children = _parentSGN->getChildren();

    SharedLock<SharedMutex> r_lock(children._lock);
    const U32 childCount = children._count;
    for (U32 i = 0u; i < childCount; ++i)
    {
        if (children._data[i]->HasComponents(ComponentType::BOUNDS))
        {
            BoundsComponent* const bComp = children._data[i]->get<BoundsComponent>();
            bComp->appendChildBBs();
            _boundingBox.add(bComp->_boundingBox);
        }
    }
    _obbCache.invalidate();
    const BoundingSphere previous = _boundingSphere;
    _boundingSphere.fromBoundingBox(_boundingBox);
    if (BoundingSphereChanged(previous, _boundingSphere))
    {
        _parentSGN->sceneGraph()->invalidateShadowBounds(
            *_parentSGN, previous, _parentSGN->usageContext() == NodeUsageContext::NODE_STATIC);
    }
}

OBB BoundsComponent::getOBB() const
{
    return _obbCache.get([this]
    {
        const mat4<F32>& worldMatrix = _containsWorldSpaceBounds
                                     ? MAT4_IDENTITY
                                     : _parentSGN->get<TransformComponent>()->getWorldMatrix();
        return CalculateBoundsOBB(_boundingBox, _refBoundingBox, _containsWorldSpaceBounds, worldMatrix);
    });
}

bool Collision( const BoundsComponent& lhs, const BoundsComponent& rhs ) noexcept
{
    return  lhs.parentSGN()->getGUID() != rhs.parentSGN()->getGUID() &&
            lhs.getBoundingSphere().collision( rhs.getBoundingSphere() ) &&
            lhs.getBoundingBox().collision( rhs.getBoundingBox() );
}

}
