// Copyright (c) 2026 DIVIDE-Studio
#include "Headers/Sphere3D.h"

#include "Core/Headers/PlatformContext.h"
#include "Core/Resources/Headers/ResourceCache.h"
#include "Geometry/Material/Headers/Material.h"
#include "Physics/Headers/CollisionGeometry.h"

namespace Divide
{
namespace
{
    constexpr F32 s_minRadius = 0.0001f;
}

Sphere3D::Sphere3D( const ResourceDescriptor<Sphere3D>& descriptor )
    : Object3D( descriptor, GetSceneNodeType<Sphere3D>() )
    , _radius( std::max( Util::UINT_TO_FLOAT( descriptor.enumValue() ), s_minRadius ) )
    , _resolution( descriptor.ID() == 0u ? 16u : descriptor.ID() )
    , _descriptor(descriptor)
{
}

bool Sphere3D::load( PlatformContext& context )
{
    const U32 vertexCount = SQUARED( _resolution );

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
    rebuildInternal();

    if ( !_descriptor.flag() )
    {
        ResourceDescriptor<Material> matDesc( "Material_" + resourceName() );
        matDesc.waitForReady( true );
        Handle<Material> matTemp = CreateResource( matDesc );
        Get( matTemp )->properties().shadingMode( ShadingMode::PBR_MR );
        setMaterialTemplate( matTemp, vb->generateAttributeMap() );
    }
    registerEditorFields( context );
    return Object3D::load(context);
}

void Sphere3D::registerEditorFields( PlatformContext& context )
{
    constexpr F32 MAX_RADIUS     = 5000.f;
    constexpr U32 MIN_RESOLUTION = 4u;
    constexpr U32 MAX_RESOLUTION = 128u; // The indices are 16-bit

    registerEditorComponent( context );

    EditorComponentField radiusField = {};
    radiusField._name       = "Radius";
    radiusField._tooltip    = "In metres, before the node's scale";
    radiusField._type       = EditorComponentFieldType::PUSH_TYPE;
    radiusField._basicType  = PushConstantType::FLOAT;
    radiusField._range      = { s_minRadius, MAX_RADIUS };
    radiusField._serialise  = false; // Saved by saveToXML
    radiusField._dataGetter = [this]( void* dataOut, [[maybe_unused]] void* userData ) noexcept
    {
        *static_cast<F32*>( dataOut ) = radius();
    };
    radiusField._dataSetter = [this]( const void* data, [[maybe_unused]] void* userData )
    {
        setRadius( CLAMPED( *static_cast<const F32*>( data ), s_minRadius, MAX_RADIUS ) );
    };
    _editorComponent->registerField( MOV( radiusField ) );

    EditorComponentField resolutionField = {};
    resolutionField._name       = "Resolution";
    resolutionField._tooltip    = "Number of segments around the sphere and from pole to pole";
    resolutionField._type       = EditorComponentFieldType::PUSH_TYPE;
    resolutionField._basicType  = PushConstantType::UINT;
    resolutionField._range      = { to_F32( MIN_RESOLUTION ), to_F32( MAX_RESOLUTION ) };
    resolutionField._serialise  = false; // Saved by saveToXML
    resolutionField._dataGetter = [this]( void* dataOut, [[maybe_unused]] void* userData ) noexcept
    {
        *static_cast<U32*>( dataOut ) = resolution();
    };
    resolutionField._dataSetter = [this]( const void* data, [[maybe_unused]] void* userData )
    {
        setResolution( CLAMPED( *static_cast<const U32*>( data ), MIN_RESOLUTION, MAX_RESOLUTION ) );
    };
    _editorComponent->registerField( MOV( resolutionField ) );
}

CollisionGeometry Sphere3D::collisionGeometry() const
{
    return { ._bounds = getBounds(), ._shape = CollisionShape::SPHERE };
}

void Sphere3D::setRadius(const F32 radius) noexcept
{
    _radius = radius;
    rebuildInternal();
}

void Sphere3D::setResolution(const U32 resolution) noexcept
{
    if (_resolution != resolution )
    {
        _resolution = resolution;
        rebuildInternal();
        rebuildDrawCommands( true );
    }
}

// SuperBible stuff
void Sphere3D::rebuildInternal()
{
    const U32 slices = _resolution;
    const U32 stacks = _resolution;

    geometryBuffer()->reset();
    const F32 drho = M_PI_f / stacks;
    const F32 dtheta = 2.0f * M_PI_f / slices;
    const F32 ds = 1.0f / slices;
    const F32 dt = 1.0f / stacks;
    F32 t = 1.0f;
    U32 index = 0;

    geometryBuffer()->setVertexCount(stacks * ((slices + 1) * 2));

    for (U32 i = 0u; i < stacks; i++) {
        const F32 rho = i * drho;
        const F32 srho = std::sin(rho);
        const F32 crho = std::cos(rho);
        const F32 srhodrho = std::sin(rho + drho);
        const F32 crhodrho = std::cos(rho + drho);

        // Many sources of OpenGL sphere drawing code uses a triangle fan
        // for the caps of the sphere. This however introduces texturing
        // artifacts at the poles on some OpenGL implementations
        F32 s = 0.0f;
        for (U32 j = 0; j <= slices; j++) {
            const F32 theta = j == slices ? 0.0f : j * dtheta;
            const F32 stheta = -std::sin(theta);
            const F32 ctheta =  std::cos(theta);

            F32 x = stheta * srho;
            F32 y = ctheta * srho;
            F32 z = crho;

            geometryBuffer()->modifyPositionValue(index, x * _radius, y * _radius, z * _radius);
            geometryBuffer()->modifyTexCoordValue(index, s, t);
            geometryBuffer()->modifyNormalValue(index, x, y, z);
            geometryBuffer()->addIndex(index++);

            x = stheta * srhodrho;
            y = ctheta * srhodrho;
            z = crhodrho;
            s += ds;

            geometryBuffer()->modifyPositionValue(index, x * _radius, y * _radius, z * _radius);
            geometryBuffer()->modifyTexCoordValue(index, s, t - dt);
            geometryBuffer()->modifyNormalValue(index, x, y, z);
            geometryBuffer()->addIndex(index++);
        }
        t -= dt;
    }

    _geometryTriangles.clear();

    // ToDo: add some depth padding for collision and nav meshes
    setBounds(BoundingBox(float3(-_radius), float3(_radius)));
}

void Sphere3D::saveToXML(const XML::Node& pt) const
{
    pt.ensureChild("radius").setValue(_radius);
    pt.ensureChild("resolution").setValue(_resolution);

    Object3D::saveToXML(pt);
}

void Sphere3D::loadFromXML(const XML::Node& pt)
{
    setRadius(pt.child("radius").value(1.0f));
    setResolution(pt.child("resolution").value(16u));

    Object3D::loadFromXML(pt);
}

} //namespace Divide
