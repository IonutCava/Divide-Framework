

#include "Headers/Box3D.h"
#include "Headers/Box3DGeometry.h"

#include "Core/Headers/PlatformContext.h"
#include "Core/Resources/Headers/ResourceCache.h"
#include "Geometry/Material/Headers/Material.h"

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

    return Object3D::load( context );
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

void Box3D::saveToXML(boost::property_tree::ptree& pt) const {
    pt.put("halfExtent.<xmlattr>.x", _halfExtent.x);
    pt.put("halfExtent.<xmlattr>.y", _halfExtent.y);
    pt.put("halfExtent.<xmlattr>.z", _halfExtent.z);

    Object3D::saveToXML(pt);
}

void Box3D::loadFromXML(const boost::property_tree::ptree& pt) {
    setHalfExtent(float3(pt.get("halfExtent.<xmlattr>.x", 1.0f),
                            pt.get("halfExtent.<xmlattr>.y", 1.0f),
                            pt.get("halfExtent.<xmlattr>.z", 1.0f)));

    Object3D::loadFromXML(pt);
}

}; //namespace Divide
