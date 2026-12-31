// Copyright (c) 2026 DIVIDE-Studio

#include "Headers/RenderingComponent.h"
#include "Headers/BoundsComponent.h"
#include "Graphs/Headers/SceneGraphNode.h"
#include "Graphs/Headers/SceneGraph.h"
#include "Core/Resources/Headers/ResourceCache.h"
#include "Geometry/Material/Headers/Material.h"
#include "Rendering/Lighting/ShadowMapping/Headers/ShadowMap.h"
#include "Rendering/RenderPass/Headers/RenderPassCuller.h"

namespace Divide {

namespace
{
    [[nodiscard]] constexpr bool ChangesShadows( const RenderingComponent::RenderOptions option ) noexcept
    {
        return option == RenderingComponent::RenderOptions::CAST_SHADOWS ||
               option == RenderingComponent::RenderOptions::IS_VISIBLE ||
               option == RenderingComponent::RenderOptions::RENDER_GEOMETRY ||
               option == RenderingComponent::RenderOptions::RENDER_WIREFRAME;
    }
}

void RenderingComponent::ForEachChildRenderable(const SceneGraphNode& node, const DELEGATE<void, RenderingComponent&>& callback)
{
    VisitNearestDescendants
    (
        node,
        [](const SceneGraphNode& parent, const auto& visitChild)
        {
            const SceneGraphNode::ChildContainer& children = parent.getChildren();
            SharedLock<SharedMutex> r_lock(children._lock);
            const U32 childCount = children._count;
            for (U32 i = 0u; i < childCount; ++i)
            {
                visitChild(*children._data[i]);
            }
        },
        [&callback](SceneGraphNode& child)
        {
            RenderingComponent* const renderable = child.get<RenderingComponent>();
            if (renderable == nullptr)
            {
                return false;
            }

            callback(*renderable);
            return true;
        }
    );
}

bool RenderingComponent::drawState(const RenderStagePass stagePass, const bool defaultState) const
{
    if (stagePass._stage == RenderStage::SHADOW &&
        !IsShadowCaster(_nodeType, renderOptionEnabled(RenderOptions::CAST_SHADOWS)))
    {
        return false;
    }
    if (ShadowMap::IsWorldAOPass(stagePass) && !DrawsInWorldAO(_nodeType))
    {
        return false;
    }
    const SceneNodeRenderState& source = _parentSGN->getNode().renderState();
    return _drawStateOverrides.drawState(stagePass, defaultState, &source);
}

bool RenderingComponent::drawStateForAllSubPasses(const RenderStagePass stagePass, const bool defaultState) const
{
    if (stagePass._stage == RenderStage::SHADOW &&
        !IsShadowCaster(_nodeType, renderOptionEnabled(RenderOptions::CAST_SHADOWS)))
    {
        return false;
    }
    const SceneNodeRenderState& source = _parentSGN->getNode().renderState();
    return _drawStateOverrides.drawStateForAllSubPasses(stagePass, defaultState, &source);
}

std::optional<bool> RenderingComponent::drawStateOverride(const RenderStagePass stagePass) const
{
    return _drawStateOverrides.drawStateOverride(stagePass);
}

void RenderingComponent::invalidateSceneLighting() const
{
    _parentSGN->invalidateWorldAO();
    invalidateShadows();
}

void RenderingComponent::invalidateShadows( const bool previouslyCastShadows ) const
{
    if ( const BoundsComponent* bounds = _parentSGN->get<BoundsComponent>(); bounds != nullptr )
    {
        _parentSGN->sceneGraph()->invalidateShadowBounds( *_parentSGN, bounds->getBoundingSphere(),
                                                          _parentSGN->usageContext() == NodeUsageContext::NODE_STATIC,
                                                          previouslyCastShadows );
    }
}

void RenderingComponent::setDrawStateOverride(const RenderStagePass stagePass, const bool state)
{
    const U64 revision = _drawStateOverrides.coverageRevision();
    _drawStateOverrides.setDrawStateOverride(stagePass, state);
    if (revision != _drawStateOverrides.coverageRevision())
    {
        invalidateSceneLighting();
    }
}

void RenderingComponent::clearDrawStateOverride(const RenderStagePass stagePass)
{
    const U64 revision = _drawStateOverrides.coverageRevision();
    _drawStateOverrides.clearDrawStateOverride(stagePass);
    if (revision != _drawStateOverrides.coverageRevision())
    {
        invalidateSceneLighting();
    }
}

bool RenderingComponent::hasTransparency() const
{
    return _materialInstance != INVALID_HANDLE<Material> && Get(_materialInstance)->hasTransparency();
}

bool RenderingComponent::worldAOContributor() const
{
    const SceneNodeType type = _nodeType;
    if (_parentSGN->isDetached() ||
        _parentSGN->hasFlag(SceneGraphNode::Flags::LOADING) ||
        !_parentSGN->hasFlag(SceneGraphNode::Flags::ACTIVE) ||
        !renderOptionEnabled(RenderOptions::IS_VISIBLE) ||
        _viewAttachment.attached() ||
        !IsShadowCaster(type, renderOptionEnabled(RenderOptions::CAST_SHADOWS)))
    {
        return false;
    }
    const BoundsComponent* bounds = _parentSGN->get<BoundsComponent>();
    if (bounds != nullptr && !_parentSGN->hasFlag(SceneGraphNode::Flags::VISIBILITY_LOCKED) &&
        bounds->getBoundingBox().getExtent().maxComponent() < Config::Lighting::WORLD_AO_MIN_CASTER_EXTENT)
    {
        return false;
    }
    bool defaultState = DrawsInWorldAO(type) &&
                        !_parentSGN->hasFlag(SceneGraphNode::Flags::IS_CONTAINER) &&
                        !RenderPassCuller::CullGeometryCategory(ShadowMap::WorldAOCullFlags(),
                            type == SceneNodeType::TYPE_VEGETATION || _parentSGN->hasFlag(SceneGraphNode::Flags::VEGETATION_TREE),
                            _parentSGN->HasComponents(ComponentType::ANIMATION), type == SceneNodeType::TYPE_TERRAIN,
                            hasTransparency());
    if (defaultState)
    {
        for (const SceneGraphNode* parent = _parentSGN->parent(); parent != nullptr; parent = parent->parent())
        {
            if (parent->getNode().type() == SceneNodeType::TYPE_SKY)
            {
                defaultState = false;
                break;
            }
        }
    }
    return drawState(ShadowMap::WorldAOStagePass(), defaultState);
}

void RenderingComponent::toggleRenderOption(RenderOptions option, bool state, bool recursive) {
    // Before the children: a node that another thread adds meanwhile copies the new value
    if (renderOptionEnabled(option) != state)
    {
        const bool previouslyCastShadows = renderOptionEnabled(RenderOptions::CAST_SHADOWS);
        state ? _renderMask |= to_U32(option) : _renderMask &= ~to_U32(option);

        if ( ChangesShadows( option ) )
        {
            invalidateShadows( previouslyCastShadows );
        }

        onRenderOptionChanged(option, state);
    }

    // Children can differ from this node, for example when they were added after it changed
    if (recursive)
    {
        ForEachChildRenderable(*_parentSGN, [option, state](RenderingComponent& child) { child.toggleRenderOption(option, state, true); });
    }
}

void RenderingComponent::loadRenderOption( const RenderOptions option, const bool state )
{
    toggleRenderOption( option, state, false );
    ForEachChildRenderable( *_parentSGN, [option, state]( RenderingComponent& child )
    {
        if ( !child._parentSGN->savedWithScene() )
        {
            child.toggleRenderOption( option, state );
        }
    } );
}

void RenderingComponent::copyParentRenderOptions()
{
    const SceneGraphNode* parent = _parentSGN->parent();
    while ( parent != nullptr && !parent->HasComponents( ComponentType::RENDERING ) )
    {
        parent = parent->parent();
    }
    if ( parent != nullptr )
    {
        const RenderingComponent* source = parent->get<RenderingComponent>();
        for ( const RenderOptions option : { RenderOptions::IS_VISIBLE, RenderOptions::CAST_SHADOWS, RenderOptions::RECEIVE_SHADOWS } )
        {
            // Again if another thread changed the parent in between
            do
            {
                toggleRenderOption( option, source->renderOptionEnabled( option ), false );
            }
            while ( renderOptionEnabled( option ) != source->renderOptionEnabled( option ) );
        }
    }
}

EditorComponentField::UndoSetter RenderingComponent::makeRenderOptionUndoSetter( const RenderOptions option, const bool newState )
{
    // Only the nodes that the edit is about to change, so that the others keep their own state
    vector<I64> changedNodes;
    const auto collect = [option, newState, &changedNodes]( const auto& self, const RenderingComponent& renderable ) -> void
    {
        if ( renderable.renderOptionEnabled( option ) != newState )
        {
            changedNodes.push_back( renderable._parentSGN->getGUID() );
        }
        ForEachChildRenderable( *renderable._parentSGN, [&self]( RenderingComponent& child ) { self( self, child ); } );
    };
    collect( collect, *this );

    return [this, option, changedNodes = MOV( changedNodes )]( const void* data )
    {
        const bool state = *static_cast<const bool*>( data );
        for ( const I64 guid : changedNodes )
        {
            const SceneGraphNode* node = _parentSGN->sceneGraph()->findNodeByGUID( guid );
            if ( node != nullptr && node->HasComponents( ComponentType::RENDERING ) )
            {
                node->get<RenderingComponent>()->toggleRenderOption( option, state, false );
            }
        }
    };
}

bool RenderingComponent::renderOptionEnabled(const RenderOptions option) const noexcept
{
    if (option == RenderOptions::RECEIVE_SHADOWS && _materialInstance != INVALID_HANDLE<Material>)
    {
        return Get(_materialInstance)->properties().receivesShadows(); // Saved with the material, so a loaded file changes it there
    }
    return _renderMask & to_base(option);
}

void RenderingComponent::onRenderOptionChanged(const RenderOptions option, const bool state)
{
    if ( option == RenderOptions::CAST_SHADOWS || option == RenderOptions::IS_VISIBLE )
    {
        _parentSGN->invalidateWorldAO( option == RenderOptions::CAST_SHADOWS );
    }
    switch (option)
    {
      case RenderOptions::RECEIVE_SHADOWS:
      {
          if (_materialInstance != INVALID_HANDLE<Material>)
          {
              Get(_materialInstance)->properties().receivesShadows(state);
          }
      } break;
      default: break;
    }
}
} //namespace Divide
