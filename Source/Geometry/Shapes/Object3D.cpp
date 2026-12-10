

#include "Headers/Object3D.h"
#include "Headers/Object3DTriangleList.h"

#include "Core/Headers/ByteBuffer.h"
#include "Core/Headers/Configuration.h"
#include "Core/Resources/Headers/ResourceCache.h"
#include "Geometry/Material/Headers/Material.h"
#include "Managers/Headers/ProjectManager.h"
#include "Physics/Headers/PXDevice.h"
#include "Platform/Video/Headers/GFXDevice.h"
#include "Platform/Video/Headers/RenderPackage.h"

#include "ECS/Components/Headers/AnimationComponent.h"
#include "ECS/Components/Headers/RenderingComponent.h"

namespace Divide {

namespace Geometry::detail
{
    bool ExtractTriangleList(const vector<U32>& indices,
                             const size_t partitionOffset,
                             const size_t partitionIndexCount,
                             const size_t vertexCount,
                             const PrimitiveTopology topology,
                             vector<uint3>& triangles)
    {
        triangles.clear();
        if ( partitionOffset > indices.size() || partitionIndexCount > indices.size() - partitionOffset )
        {
            return false;
        }

        if ( (topology == PrimitiveTopology::TRIANGLES && partitionIndexCount % 3u != 0u) ||
             (topology != PrimitiveTopology::TRIANGLES && topology != PrimitiveTopology::TRIANGLE_STRIP) )
        {
            return false;
        }

        const size_t indexEnd = partitionOffset + partitionIndexCount;
        for ( size_t i = partitionOffset; i < indexEnd; ++i )
        {
            if ( indices[i] >= vertexCount )
            {
                return false;
            }
        }

        const auto appendIfNonDegenerate = [&triangles](const uint3& triangle)
        {
            if ( triangle.x != triangle.y && triangle.x != triangle.z && triangle.y != triangle.z )
            {
                triangles.push_back(triangle);
            }
        };

        if ( topology == PrimitiveTopology::TRIANGLES )
        {
            triangles.reserve(partitionIndexCount / 3u);
            for ( size_t i = partitionOffset; i < indexEnd; i += 3u )
            {
                appendIfNonDegenerate(uint3{ indices[i], indices[i + 1u], indices[i + 2u] });
            }
        }
        else
        {
            if ( partitionIndexCount >= 3u )
            {
                triangles.reserve(partitionIndexCount - 2u);
            }

            for ( size_t i = 2u; i < partitionIndexCount; ++i )
            {
                uint3 triangle{ indices[partitionOffset + i - 2u],
                                indices[partitionOffset + i - 1u],
                                indices[partitionOffset + i] };
                if ( i % 2u != 0u )
                {
                    std::swap(triangle.y, triangle.z);
                }
                appendIfNonDegenerate(triangle);
            }
        }

        return true;
    }
}

Object3D::Object3D( const ResourceDescriptorBase& descriptor, const SceneNodeType type)
    : SceneNode(descriptor,
                type,
                to_base(ComponentType::TRANSFORM) | to_base(ComponentType::BOUNDS) | to_base(ComponentType::RENDERING))
{
    _geometryPartitionIDs.fill(VertexBuffer::INVALID_PARTITION_ID);
    _geometryPartitionIDs[0] = 0u;
}

bool Object3D::hasGeometryBuffer() const noexcept
{
    return _geometryBuffer != nullptr;
}

VertexBuffer* Object3D::geometryBuffer()
{
    DIVIDE_ASSERT(_geometryBuffer != nullptr);
    return _geometryBuffer.get();
}

VertexBuffer* Object3D::geometryBuffer(GFXDevice& context, const VertexBuffer::Descriptor& descriptor) noexcept
{
    _geometryBuffer = context.newVB(descriptor);
    return _geometryBuffer.get();

}

void Object3D::setMaterialTemplate( const Handle<Material> material, const AttributeMap& geometryAttributes )
{
    SceneNode::setMaterialTemplate( material, geometryAttributes );

 
}

void Object3D::prepareRender(SceneGraphNode* sgn,
                             RenderingComponent& rComp,
                             RenderPackage& pkg,
                             GFX::MemoryBarrierCommand& postDrawMemCmd,
                             RenderStagePass renderStagePass,
                             const CameraSnapshot& cameraSnapshot,
                             bool refreshData)
{
    if (hasGeometryBuffer())
    {
        geometryBuffer()->commitData(postDrawMemCmd);
        rComp.setIndexBufferElementOffset(geometryBuffer()->firstIndexOffsetCount());
    }

    SceneNode::prepareRender(sgn, rComp, pkg, postDrawMemCmd, renderStagePass, cameraSnapshot, refreshData);
}

void Object3D::buildDrawCommands(SceneGraphNode* sgn, GenericDrawCommandContainer& cmdsOut)
{
    PROFILE_SCOPE_AUTO( Profiler::Category::Scene );

    if (hasGeometryBuffer())
    {
        if (cmdsOut.size() == 0u)
        {
            GenericDrawCommand& cmd = cmdsOut.emplace_back();
            toggleOption( cmd, CmdRenderOptions::RENDER_INDIRECT );

            cmd._sourceBuffers = geometryBuffer()->handles().data();
            cmd._sourceBuffersCount = geometryBuffer()->handles().size();
            cmd._cmd.indexCount = to_U32(geometryBuffer()->getPartitionIndexCount(_geometryPartitionIDs[0]));
            cmd._cmd.firstIndex = to_U32(geometryBuffer()->getPartitionOffset(_geometryPartitionIDs[0]));
            cmd._cmd.instanceCount = sgn->instanceCount();
        }
        
        U16 prevID = 0;
        RenderingComponent* rComp = sgn->get<RenderingComponent>();
        DIVIDE_ASSERT(rComp != nullptr);

        for (U8 i = 0; i < to_U8(_geometryPartitionIDs.size()); ++i)
        {
            U16 id = _geometryPartitionIDs[i];
            if (id == U16_MAX)
            {
                DIVIDE_ASSERT(i > 0);
                id = prevID;
            }

            rComp->setLoDIndexOffset(i, geometryBuffer()->getPartitionOffset(id), geometryBuffer()->getPartitionIndexCount(id));
            prevID = id;
        }
    }

    SceneNode::buildDrawCommands(sgn, cmdsOut);
}

// Create a list of triangles from the vertices + indices lists based on primitive type
bool Object3D::computeTriangleList(const U16 partitionID, const bool force)
{
    if ( _geometryBuffer == nullptr )
    {
        return true;
    }

    if ( _geometryBuffer->getIndexCount() == 0)
    {
        return false;
    }

    // We can't have a VB without vertex positions
    DIVIDE_ASSERT(!_geometryBuffer->getVertices().empty(), "Object3D error: computeTriangleList called with no position data available!");

    if(partitionID >= _geometryTriangles.size())
    {
        _geometryTriangles.resize(partitionID + 1);
    }

    vector<uint3>& triangles = _geometryTriangles[partitionID];
    if (!force && !triangles.empty())
    {
        return true;
    }

    const PrimitiveTopology topology = GetGeometryTopology();
    if ( !Geometry::detail::ExtractTriangleList(_geometryBuffer->getIndices(),
                                                _geometryBuffer->getPartitionOffset(partitionID),
                                                _geometryBuffer->getPartitionIndexCount(partitionID),
                                                _geometryBuffer->getVertices().size(),
                                                topology,
                                                triangles) )
    {
        return false;
    }

    DIVIDE_ASSERT(!triangles.empty(), "Object3D error: computeTriangleList() failed to generate any triangles!");
    return true;
}

bool Object3D::saveCache(ByteBuffer& outputBuffer) const
{
    if (SceneNode::saveCache(outputBuffer))
    {
        if (IsPrimitive(type()))
        {
            outputBuffer << to_U8(type());
        }
        else
        {
            outputBuffer << string(resourceName().c_str());
        }
        return true;
    }

    return false;
};

bool Object3D::loadCache(ByteBuffer& inputBuffer)
{
    if (SceneNode::loadCache(inputBuffer))
    {
        if (IsPrimitive(type()))
        {
            U8 index = 0u;
            inputBuffer >> index;
            if (index != to_U8(type()))
            {
                return false;
            }
        }
        else
        {
            string tempName = {};
            inputBuffer >> tempName;
            DIVIDE_ASSERT(tempName == resourceName().c_str());
        }

        return true;
    }

    return false;
}

void Object3D::saveToXML(const XML::Node& pt) const
{
    if (IsPrimitive(type()))
    {
        pt.ensureChild("model").setText(Names::sceneNodeType[to_base(type())]);
    }
    else
    {
        pt.ensureChild("model").setText(resourceName().c_str());
    }

    SceneNode::saveToXML(pt);
}

void Object3D::loadFromXML(const XML::Node& pt)
{
    string temp;
    if (IsPrimitive(type()))
    {
        temp = string{ pt.child("model").textOr(Names::sceneNodeType[to_base( type() )]) };
        DIVIDE_ASSERT(temp == Names::sceneNodeType[to_base( type() )]);
    }
    else
    {
        temp = string{ pt.child("model").textOr(resourceName().c_str()) };
        DIVIDE_ASSERT(temp == resourceName().c_str());
    }

    SceneNode::loadFromXML(pt);
}

};
