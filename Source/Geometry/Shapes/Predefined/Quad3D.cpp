// Copyright (c) 2026 DIVIDE-Studio
// Copyright (c) 2009-2026 Ionut Cava

#include "Headers/Quad3D.h"

#include "Core/Headers/PlatformContext.h"
#include "Core/Resources/Headers/ResourceCache.h"
#include "Geometry/Material/Headers/Material.h"
#include "Physics/Headers/CollisionGeometry.h"

namespace Divide
{
    Quad3D::Quad3D( const ResourceDescriptor<Quad3D>& descriptor )
        : Object3D( descriptor, GetSceneNodeType<Quad3D>() )
        , _descriptor( descriptor )
    {
    }

    bool Quad3D::load( PlatformContext& context )
    {
        constexpr F32 s_minSideLength = 0.0001f;

        const uint3 sizeIn = _descriptor.data();

        float3 targetSize{
            Util::UINT_TO_FLOAT( sizeIn.x ),
            Util::UINT_TO_FLOAT( sizeIn.y ),
            Util::UINT_TO_FLOAT( sizeIn.z )
        };
        if ( sizeIn.x == 0u && sizeIn.y == 0u && sizeIn.z == 0u )
        {
            targetSize.xy = { s_minSideLength, s_minSideLength };
        }
        else if ( (sizeIn.x == 0u && sizeIn.y == 0u) ||
                  (sizeIn.x == 0u && sizeIn.z == 0u) )
        {
            targetSize.x = s_minSideLength;
        }
        else if ( sizeIn.y == 0u && sizeIn.z == 0u )
        {
            targetSize.y = s_minSideLength;
        }

        const U16 indices[] = { 2, 0, 1, 1, 2, 3, 1, 0, 2, 2, 1, 3 };

        const F32 halfExtentX = targetSize.x * 0.5f;
        const F32 halfExtentY = targetSize.y * 0.5f;
        const F32 halfExtentZ = targetSize.z * 0.5f;

        const bool doubleSided = _descriptor.mask().b[0] == 0;

        VertexBuffer::Descriptor vbDescriptor
        {
            ._name = resourceName(),
            ._smallIndices = true,
            ._keepCPUData = true,
            ._allowDynamicUpdates = true
        };

        VertexBuffer* vb = geometryBuffer(context.gfx(), vbDescriptor );

        vb->setVertexCount( 4 );
        vb->modifyPositionValue( 0, -halfExtentX, halfExtentY, -halfExtentZ ); // TOP LEFT
        vb->modifyPositionValue( 1, halfExtentX, halfExtentY, -halfExtentZ ); // TOP RIGHT
        vb->modifyPositionValue( 2, -halfExtentX, -halfExtentY, halfExtentZ ); // BOTTOM LEFT
        vb->modifyPositionValue( 3, halfExtentX, -halfExtentY, halfExtentZ ); // BOTTOM RIGHT

        vb->modifyNormalValue( 0, 0, 0, -1 );
        vb->modifyNormalValue( 1, 0, 0, -1 );
        vb->modifyNormalValue( 2, 0, 0, -1 );
        vb->modifyNormalValue( 3, 0, 0, -1 );

        vb->modifyTexCoordValue( 0, 0, 1 );
        vb->modifyTexCoordValue( 1, 1, 1 );
        vb->modifyTexCoordValue( 2, 0, 0 );
        vb->modifyTexCoordValue( 3, 1, 0 );

        const U8 indicesCount = doubleSided ? 12 : 6;
        for ( U8 i = 0; i < indicesCount; i++ )
        {
            // CCW draw order
            vb->addIndex( indices[i] );
            //  v0----v1
            //   |    |
            //   |    |
            //  v2----v3
        }

        vb->computeTangents();

        recomputeBounds();

        if ( !_descriptor.flag() )
        {
            ResourceDescriptor<Material> matDesc( "Material_" + resourceName() );
            matDesc.waitForReady( true );
            Handle<Material> matTemp = CreateResource( matDesc );
            Get( matTemp )->properties().shadingMode( ShadingMode::PBR_MR );
            setMaterialTemplate( matTemp, vb->generateAttributeMap() );
        }

        if ( edges().has_value() )
        {
            registerEditorFields( context );
        }
        return Object3D::load(context);
    }

    void Quad3D::registerEditorFields( PlatformContext& context )
    {
        registerEditorComponent( context );

        EditorComponentField sizeField = {};
        sizeField._name       = "Size";
        sizeField._tooltip    = "Width and height in metres, before the node's scale";
        sizeField._type       = EditorComponentFieldType::PUSH_TYPE;
        sizeField._basicType  = PushConstantType::VEC2;
        sizeField._range      = { Quad3DGeometry::MIN_SIDE_LENGTH, Quad3DGeometry::MAX_SIDE_LENGTH };
        sizeField._serialise  = false; // The edges are saved
        sizeField._dataGetter = [this]( void* dataOut, [[maybe_unused]] void* userData )
        {
            *static_cast<float2*>( dataOut ) = Quad3DGeometry::Size( edges().value_or( Quad3DGeometry::Edges{} ) );
        };
        sizeField._dataSetter = [this]( const void* data, [[maybe_unused]] void* userData )
        {
            if ( const std::optional<Quad3DGeometry::Edges> current = edges() )
            {
                edges( Quad3DGeometry::Resize( *current, *static_cast<const float2*>( data ) ) );
            }
        };
        _editorComponent->registerField( MOV( sizeField ) );
    }

    BoundingBox Quad3D::ColliderBounds( BoundingBox localBounds ) noexcept
    {
        localBounds._max.z = std::max( localBounds._min.z, localBounds._max.z - BOUNDS_DEPTH_MARGIN );
        return localBounds;
    }

    CollisionGeometry Quad3D::collisionGeometry() const
    {
        return { ._bounds = ColliderBounds( getBounds() ), ._shape = CollisionShape::BOX };
    }

    float3 Quad3D::getCorner( const CornerLocation corner )
    {
        switch ( corner )
        {
            case CornerLocation::TOP_LEFT:     return geometryBuffer()->getPosition( 0 );
            case CornerLocation::TOP_RIGHT:    return geometryBuffer()->getPosition( 1 );
            case CornerLocation::BOTTOM_LEFT:  return geometryBuffer()->getPosition( 2 );
            case CornerLocation::BOTTOM_RIGHT: return geometryBuffer()->getPosition( 3 );
            default:                           break;
        }

        DIVIDE_UNEXPECTED_CALL();
    }

    void Quad3D::setNormal( const CornerLocation corner, const float3& normal )
    {
        switch ( corner )
        {
            case CornerLocation::TOP_LEFT:
                geometryBuffer()->modifyNormalValue( 0, normal );
                break;
            case CornerLocation::TOP_RIGHT:
                geometryBuffer()->modifyNormalValue( 1, normal );
                break;
            case CornerLocation::BOTTOM_LEFT:
                geometryBuffer()->modifyNormalValue( 2, normal );
                break;
            case CornerLocation::BOTTOM_RIGHT:
                geometryBuffer()->modifyNormalValue( 3, normal );
                break;
            case CornerLocation::CORNER_ALL:
            {
                geometryBuffer()->modifyNormalValue( 0, normal );
                geometryBuffer()->modifyNormalValue( 1, normal );
                geometryBuffer()->modifyNormalValue( 2, normal );
                geometryBuffer()->modifyNormalValue( 3, normal );
            } break;

            default: DIVIDE_UNEXPECTED_CALL();
        }
    }

    void Quad3D::setCorner( const CornerLocation corner, const float3& value )
    {
        switch ( corner )
        {
            case CornerLocation::TOP_LEFT:
                geometryBuffer()->modifyPositionValue( 0, value );
                break;
            case CornerLocation::TOP_RIGHT:
                geometryBuffer()->modifyPositionValue( 1, value );
                break;
            case CornerLocation::BOTTOM_LEFT:
                geometryBuffer()->modifyPositionValue( 2, value );
                break;
            case CornerLocation::BOTTOM_RIGHT:
                geometryBuffer()->modifyPositionValue( 3, value );
                break;
            default:
                break;
        }

        recomputeBounds();
    }

    // rect.xy = Top Left; rect.zw = Bottom right
    // Remember to invert for 2D mode
    void Quad3D::setDimensions( const float4& rect )
    {
        geometryBuffer()->modifyPositionValue( 0, rect.x, rect.w, 0 );
        geometryBuffer()->modifyPositionValue( 1, rect.z, rect.w, 0 );
        geometryBuffer()->modifyPositionValue( 2, rect.x, rect.y, 0 );
        geometryBuffer()->modifyPositionValue( 3, rect.z, rect.y, 0 );

        recomputeBounds();
    }

    std::optional<Quad3DGeometry::Edges> Quad3D::edges() const
    {
        const VertexBuffer& vertices = *_geometryBuffer;
        for ( U32 i = 0u; i < 4u; ++i )
        {
            if ( !IS_ZERO( vertices.getPosition( i ).z ) )
            {
                return std::nullopt;
            }
        }

        const float3& topLeft     = vertices.getPosition( 0u );
        const float3& bottomRight = vertices.getPosition( 3u );
        return Quad3DGeometry::Edges
        {
            ._left   = topLeft.x,
            ._bottom = bottomRight.y,
            ._right  = bottomRight.x,
            ._top    = topLeft.y
        };
    }

    void Quad3D::edges( const Quad3DGeometry::Edges& edges )
    {
        setDimensions( { edges._left, edges._bottom, edges._right, edges._top } );
    }

    void Quad3D::saveToXML( const XML::Node& pt ) const
    {
        if ( const std::optional<Quad3DGeometry::Edges> current = edges() )
        {
            Quad3DGeometry::SaveEdges( *current, pt );
        }

        Object3D::saveToXML( pt );
    }

    void Quad3D::loadFromXML( const XML::Node& pt )
    {
        if ( const std::optional<Quad3DGeometry::Edges> saved = Quad3DGeometry::LoadEdges( pt ) )
        {
            edges( *saved );
        }
        else if ( edges() && !Quad3DGeometry::HasEdges( pt ) )
        {
            edges( Quad3DGeometry::Edges{} );
        }

        Object3D::loadFromXML( pt );
    }

    void Quad3D::recomputeBounds()
    {
        const VertexBuffer* vertices = geometryBuffer();
        BoundingBox bounds{ vertices->getPosition( 0u ), vertices->getPosition( 0u ) };
        for ( U32 i = 1u; i < 4u; ++i )
        {
            bounds.add( vertices->getPosition( i ) );
        }
        bounds._max.z += BOUNDS_DEPTH_MARGIN;
        setBounds( bounds );
    }

} //namespace Divide
