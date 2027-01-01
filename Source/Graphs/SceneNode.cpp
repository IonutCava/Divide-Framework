// Copyright (c) 2026 DIVIDE-Studio

#include "Headers/SceneNode.h"

#include "Core/Headers/ByteBuffer.h"
#include "Core/Resources/Headers/ResourceCache.h"
#include "Core/Headers/PlatformContext.h"
#include "Geometry/Material/Headers/Material.h"
#include "Geometry/Shapes/Headers/Object3D.h"
#include "Managers/Headers/ProjectManager.h"
#include "Physics/Headers/CollisionGeometry.h"
#include "Utility/Headers/XMLNode.h"

#include "ECS/Components/Headers/BoundsComponent.h"

namespace Divide
{

constexpr U16 BYTE_BUFFER_VERSION = 1u;

namespace Names
{
    const char* sceneNodeType[to_base(SceneNodeType::COUNT) + 1u] = 
    {
        "SPHERE_3D", "BOX_3D", "QUAD_3D", "MESH", "SUBMESH", "TERRAIN", "TRANSFORM",
        "WATER", "PARTICLE_EMITTER", "SKY", "INFINITE_PLANE", "VEGETATION_GRASS", "UNKNOWN"
    };
}
SceneNode::SceneNode( const ResourceDescriptorBase& descriptor, const SceneNodeType type, const U32 requiredComponentMask)
    : CachedResource( descriptor, Names::sceneNodeType[to_base( type )] )
    , _type(type)
{
    _requiredComponentMask |= requiredComponentMask;
}

SceneNode::~SceneNode()
{
    DIVIDE_ASSERT(_materialTemplate == INVALID_HANDLE<Material>);
}

void SceneNode::registerEditorComponent( PlatformContext& context )
{
    _editorComponent = std::make_unique<EditorComponent>( context, ComponentType::COUNT, typeName() );
}

void SceneNode::sceneUpdate([[maybe_unused]] const U64 deltaTimeUS,
                            [[maybe_unused]] SceneGraphNode* sgn,
                            [[maybe_unused]] SceneState& sceneState)
{
}

void SceneNode::prepareRender([[maybe_unused]] SceneGraphNode* sgn,
                              [[maybe_unused]] RenderingComponent& rComp,
                              [[maybe_unused]] RenderPackage& pkg,
                              [[maybe_unused]] GFX::MemoryBarrierCommand& postDrawMemCmd,
                              [[maybe_unused]] const RenderStagePass renderStagePass,
                              [[maybe_unused]] const CameraSnapshot& cameraSnapshot,
                              [[maybe_unused]] bool refreshData)
{
    DIVIDE_ASSERT(getState() == ResourceState::RES_LOADED);
}

void SceneNode::postLoad(SceneGraphNode* sgn)
{
    sgn->postLoad();
}

BoundingBox SceneNode::getBounds() const noexcept
{
    SharedLock<SharedMutex> r_lock(_boundsLock);
    return _boundingBox;
}

void SceneNode::setBounds(const BoundingBox& aabb)
{
    LockGuard<SharedMutex> w_lock(_boundsLock);
    const bool changed = _boundingBox != aabb;
    _boundingBox.set(aabb);
    if (changed)
    {
        _boundsRevision.fetch_add(1u, std::memory_order_release);
    }
    _boundsChanges.markChanged();
}

Handle<Material> SceneNode::getMaterialTemplate() const
{
    return _materialTemplate;
}

PrimitiveTopology SceneNode::GetGeometryTopology() const noexcept
{
    if (!Is3DObject(_type)) [[unlikely]]
    {
        return PrimitiveTopology::COUNT;
    }
    if (_type == SceneNodeType::TYPE_BOX_3D ||
        _type == SceneNodeType::TYPE_MESH ||
        _type == SceneNodeType::TYPE_SUBMESH)
    {
        return PrimitiveTopology::TRIANGLES;
    }

    return PrimitiveTopology::TRIANGLE_STRIP;
}

void SceneNode::setMaterialTemplate(const Handle<Material> material, const AttributeMap& geometryAttributes )
{
    const bool materialChanged = _materialTemplate != material;
    const bool geometryChanged = _geometryAttributes != geometryAttributes;

    if ( !materialChanged && !geometryChanged)
    {
        return;
    }

    if ( materialChanged && _materialTemplate != INVALID_HANDLE<Material> )
    {
        if ( material != INVALID_HANDLE<Material> )
        {
            Console::printfn( LOCALE_STR( "REPLACE_MATERIAL" ), to_U32(_materialTemplate._index), to_U32(material._index));
        }

        DestroyResource( _materialTemplate );
    }

    _materialTemplate = material;
    _geometryAttributes = geometryAttributes;

    if (_materialTemplate != INVALID_HANDLE<Material>)
    {
        Material* mat = Get<Material>(_materialTemplate);
        PrimitiveTopology topology = mat->topology();
        if ( topology == PrimitiveTopology::COUNT )
        {
            topology = GetGeometryTopology();
        }

        DIVIDE_ASSERT(topology != PrimitiveTopology::COUNT);
        Get<Material>(_materialTemplate)->setPipelineLayout( topology, _geometryAttributes);
    }
}

bool SceneNode::load( PlatformContext& context )
{
    return CachedResource::load( context );
}

bool SceneNode::postLoad() 
{
    return CachedResource::postLoad();
}

bool SceneNode::unload()
{
    setMaterialTemplate( INVALID_HANDLE<Material> );
    _editorComponent.reset();
    {
        LockGuard<Mutex> lock( _editorXMLLock );
        _pendingEditorXML.reset();
        _editorFieldsRegistered = false;
    }
    return CachedResource::unload();
}

void SceneNode::buildDrawCommands([[maybe_unused]] SceneGraphNode* sgn,
                                  [[maybe_unused]] GenericDrawCommandContainer& cmdsOut)
{
}

void SceneNode::onNetworkSend([[maybe_unused]] SceneGraphNode* sgn, [[maybe_unused]] Networking::NetworkPacket& dataOut) const
{
}

void SceneNode::onNetworkReceive([[maybe_unused]] SceneGraphNode* sgn, [[maybe_unused]] Networking::NetworkPacket& dataIn) const
{
}

bool SceneNode::saveCache(ByteBuffer& outputBuffer) const
{
    outputBuffer << BYTE_BUFFER_VERSION;

    const size_t block = outputBuffer.beginBlock();
    const bool ret = _editorComponent == nullptr ||
                     Attorney::EditorComponentSceneGraphNode::saveCache( *_editorComponent, outputBuffer );
    outputBuffer.endBlock( block );
    return ret;
}

bool SceneNode::loadCache(ByteBuffer& inputBuffer)
{
    auto tempVer = decltype(BYTE_BUFFER_VERSION){0};
    inputBuffer >> tempVer;
    size_t blockEnd = 0u;
    if ( tempVer != BYTE_BUFFER_VERSION || !inputBuffer.readBlock( blockEnd ) )
    {
        return false;
    }

    // Some nodes create their editor component late, so it can exist only when saving or only when loading
    const bool ret = _editorComponent == nullptr || inputBuffer.rpos() == blockEnd ||
                     Attorney::EditorComponentSceneGraphNode::loadCache( *_editorComponent, inputBuffer );
    DIVIDE_UNUSED( inputBuffer.rpos( blockEnd ) );
    return ret;
}

U8 SceneNode::dirtyFlushMask() const noexcept
{
    return to_base( DirtyFlushType::NONE );
}

U8 SceneNode::dirtyFlushMaskForEvent( const U8 eventMask ) const noexcept
{
    DIVIDE_UNUSED( eventMask );
    return dirtyFlushMask();
}

void SceneNode::flushSceneData( [[maybe_unused]] SceneGraphNode* sgn, [[maybe_unused]] SceneState& sceneState )
{
}

CollisionGeometry SceneNode::collisionGeometry() const
{
    return {};
}

bool SceneNode::extractWaterBodyData( [[maybe_unused]] const SceneGraphNode* sgn, [[maybe_unused]] WaterBodyData& dataOut ) const
{
    return false;
}

void SceneNode::saveToXML(const XML::Node& pt) const
{
    if ( _editorComponent != nullptr )
    {
        Attorney::EditorComponentSceneGraphNode::saveToXML( *_editorComponent, pt );
    }
}

void SceneNode::loadFromXML(const XML::Node& pt)
{
    const XML::Node block = pt.child( typeName().c_str() );
    if ( !block.firstChild().valid() )
    {
        return;
    }

    // Shared resources (e.g. one Mesh behind several scene nodes) receive their XML from parallel asset-loader tasks.
    LockGuard<Mutex> lock( _editorXMLLock );
    if ( _editorFieldsRegistered )
    {
        loadEditorFieldsFromXML( pt );
        return;
    }

    _pendingEditorXML = std::make_unique<XML::Document>();
    _pendingEditorXML->root().appendCopy( block );
}

bool SceneNode::matchesXML( [[maybe_unused]] const XML::Node& pt ) const
{
    return true;
}

void SceneNode::finishPostLoad()
{
    LockGuard<Mutex> lock( _editorXMLLock );
    _editorFieldsRegistered = true;
    if ( _pendingEditorXML != nullptr )
    {
        const std::unique_ptr<XML::Document> pendingXML = MOV( _pendingEditorXML );
        loadEditorFieldsFromXML( pendingXML->root() );
    }
}

void SceneNode::loadEditorFieldsFromXML(const XML::Node& pt)
{
    if ( _editorComponent != nullptr )
    {
        Attorney::EditorComponentSceneGraphNode::loadFromXML( *_editorComponent, pt );
        onEditorFieldsLoaded();
    }
}

void SceneNode::onEditorFieldsLoaded()
{
}

TransformNode::TransformNode( const ResourceDescriptor<TransformNode>& descriptor )
    : SceneNode( descriptor, 
                 GetSceneNodeType<TransformNode>(),
                 to_base( ComponentType::TRANSFORM ) | to_base( ComponentType::BOUNDS ) )
{
}

} //namespace Divide
