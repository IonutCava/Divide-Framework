

#include "Headers/Box3D.h"
#include "Headers/Box3DGeometry.h"

#include "Core/Headers/PlatformContext.h"
#include "Core/Resources/Headers/ResourceCache.h"
#include "Geometry/Material/Headers/Material.h"
#include "Physics/Headers/CollisionGeometry.h"

namespace Divide {

Box3D::Box3D( const ResourceDescriptor<Box3D>& descriptor )
    : Object3D( descriptor, GetSceneNodeType<Box3D>() )
    , _descriptor(descriptor)
{
}

bool Box3D::load( PlatformContext& context )
{
    constexpr F32 s_minSideLength = 0.0001f;

    const float3 targetSize
    {
        std::max( Util::UINT_TO_FLOAT( _descriptor.data().x ), s_minSideLength ),
        std::max( Util::UINT_TO_FLOAT( _descriptor.data().y ), s_minSideLength ),
        std::max( Util::UINT_TO_FLOAT( _descriptor.data().z ), s_minSideLength )
    };

    _halfExtent.set( targetSize / 2);

    const size_t vertexCount = std::size( Box3DGeometry::Vertices );
    VertexBuffer::Descriptor vbDescriptor
    {
        ._name = resourceName(),
        ._smallIndices = vertexCount < U16_MAX,
        ._keepCPUData = true,
        ._allowDynamicUpdates = true
    };

    VertexBuffer* vb = geometryBuffer(context.gfx(), vbDescriptor );
    vb->setVertexCount( vertexCount );
    vb->reserveIndexCount( vertexCount );

    for (const U16 idx : Box3DGeometry::Indices)
    {
        vb->addIndex(idx);
    }

    for (U32 i = 0u; i < vertexCount; ++i)
    {
        vb->modifyPositionValue(i, Box3DGeometry::Vertices[i] * _halfExtent);
        vb->modifyTexCoordValue(i, Box3DGeometry::TexCoords[i % Box3DGeometry::VERTICES_PER_FACE]);
        vb->modifyNormalValue(i, Box3DGeometry::FaceNormals[i / Box3DGeometry::VERTICES_PER_FACE]);
    }

    setBounds(BoundingBox(-_halfExtent, _halfExtent));

    if ( !_descriptor.flag() )
    {
        ResourceDescriptor<Material> matDesc( "Material_" + resourceName() );
        matDesc.waitForReady( true );
        Handle<Material> matTemp = CreateResource( matDesc );
        Get( matTemp )->properties().shadingMode( ShadingMode::PBR_MR );
        setMaterialTemplate( matTemp, vb->generateAttributeMap() );
    }

    registerEditorFields( context );
    return Object3D::load( context );
}

void Box3D::registerEditorFields( PlatformContext& context )
{
    constexpr F32 MIN_SIDE_LENGTH = 0.001f;
    constexpr F32 MAX_SIDE_LENGTH = 10000.f;

    registerEditorComponent( context );

    EditorComponentField sizeField = {};
    sizeField._name       = "Size";
    sizeField._tooltip    = "Side lengths in metres, before the node's scale";
    sizeField._type       = EditorComponentFieldType::PUSH_TYPE;
    sizeField._basicType  = PushConstantType::VEC3;
    sizeField._range      = { MIN_SIDE_LENGTH, MAX_SIDE_LENGTH };
    sizeField._serialise  = false; // The half extent is saved
    sizeField._dataGetter = [this]( void* dataOut, [[maybe_unused]] void* userData ) noexcept
    {
        *static_cast<float3*>( dataOut ) = getHalfExtent() * 2.f;
    };
    sizeField._dataSetter = [this]( const void* data, [[maybe_unused]] void* userData )
    {
        const float3& size = *static_cast<const float3*>( data );
        setHalfExtent( float3{ CLAMPED( size.x, MIN_SIDE_LENGTH, MAX_SIDE_LENGTH ),
                               CLAMPED( size.y, MIN_SIDE_LENGTH, MAX_SIDE_LENGTH ),
                               CLAMPED( size.z, MIN_SIDE_LENGTH, MAX_SIDE_LENGTH ) } * 0.5f );
    };
    _editorComponent->registerField( MOV( sizeField ) );
}

CollisionGeometry Box3D::collisionGeometry() const
{
    return { ._bounds = getBounds(), ._shape = CollisionShape::BOX };
}

void Box3D::setHalfExtent(const float3& halfExtent)
{
    _halfExtent = halfExtent;

    for (U32 i = 0u; i < std::size(Box3DGeometry::Vertices); ++i)
    {
        geometryBuffer()->modifyPositionValue(i, Box3DGeometry::Vertices[i] * _halfExtent);
    }
    setBounds(BoundingBox(-_halfExtent, _halfExtent));
}

void Box3D::fromPoints(const std::initializer_list<float3>& points,
                        const float3& halfExtent) {

    geometryBuffer()->modifyPositionValues(0, points);
    _halfExtent = halfExtent;
    setBounds(BoundingBox(-_halfExtent * 0.5f, _halfExtent * 0.5f));
}

const float3& Box3D::getHalfExtent() const noexcept {
    return _halfExtent;
}

void Box3D::saveToXML(const XML::Node& pt) const
{
    pt.ensureChild("halfExtent").setAttribute("x", _halfExtent.x);
    pt.ensureChild("halfExtent").setAttribute("y", _halfExtent.y);
    pt.ensureChild("halfExtent").setAttribute("z", _halfExtent.z);

    Object3D::saveToXML(pt);
}

void Box3D::loadFromXML(const XML::Node& pt)
{
    setHalfExtent(float3(pt.child("halfExtent").attribute("x", 1.0f),
                            pt.child("halfExtent").attribute("y", 1.0f),
                            pt.child("halfExtent").attribute("z", 1.0f)));

    Object3D::loadFromXML(pt);
}

}; //namespace Divide
