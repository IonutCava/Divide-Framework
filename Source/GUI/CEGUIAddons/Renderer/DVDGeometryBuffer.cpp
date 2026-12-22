

/***********************************************************************
    created:    Wed, 8th Feb 2012
    author:     Lukas E Meindl (based on code by Paul D Turner)
*************************************************************************/
/***************************************************************************
 *   Copyright (C) 2004 - 2012 Paul D Turner & The CEGUI Development Team
 *
 *   Permission is hereby granted, free of charge, to any person obtaining
 *   a copy of this software and associated documentation files (the
 *   "Software"), to deal in the Software without restriction, including
 *   without limitation the rights to use, copy, modify, merge, publish,
 *   distribute, sublicense, and/or sell copies of the Software, and to
 *   permit persons to whom the Software is furnished to do so, subject to
 *   the following conditions:
 *
 *   The above copyright notice and this permission notice shall be
 *   included in all copies or substantial portions of the Software.
 *
 *   THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND,
 *   EXPRESS OR IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF
 *   MERCHANTABILITY, FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT.
 *   IN NO EVENT SHALL THE AUTHORS BE LIABLE FOR ANY CLAIM, DAMAGES OR
 *   OTHER LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE,
 *   ARISING FROM, OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR
 *   OTHER DEALINGS IN THE SOFTWARE.
 ***************************************************************************/


#include "Headers/DVDGeometryBuffer.h"
#include "Headers/DVDTexture.h"
#include "Headers/CEGUIRenderer.h"

#include "CEGUI/RenderEffect.h"
#include "CEGUI/Vertex.h"

#include "Core/Resources/Headers/ResourceCache.h"
#include "Platform/Video/Headers/GFXDevice.h"
#include "Platform/Video/Buffers/VertexBuffer/Headers/GPUBuffer.h"

#ifndef GLM_FORCE_DEPTH_ZERO_TO_ONE
#define GLM_FORCE_DEPTH_ZERO_TO_ONE
#endif

#include "glm/glm.hpp"
#include "glm/gtc/quaternion.hpp"
#include "glm/gtc/matrix_transform.hpp"

// Start of CEGUI namespace section
namespace CEGUI
{

//----------------------------------------------------------------------------//
DVDGeometryBuffer::DVDGeometryBuffer( CEGUIRenderer& owner)
    : _owner( &owner )
{
    createBuffer();

    _sampler._wrapU = Divide::TextureWrap::CLAMP_TO_EDGE;
    _sampler._wrapV = Divide::TextureWrap::CLAMP_TO_EDGE;
    _sampler._wrapW = Divide::TextureWrap::CLAMP_TO_EDGE;
    _sampler._anisotropyLevel = 0u;
}

void DVDGeometryBuffer::draw() const
{
    using namespace Divide;

    uploadVertices();

    const CEGUI::Rectf viewPort = _owner->getActiveViewPort();

    GFX::CommandBuffer* cmdBuffer = _owner->cmdBuffer();
    Divide::Rect<I32>& clipRect = GFX::EnqueueCommand<GFX::SetScissorCommand>( *cmdBuffer )->_rect;

    clipRect.offsetX = to_I32( _clipRect.left() );
    clipRect.offsetY = to_I32( viewPort.getHeight() - _clipRect.bottom() );
    clipRect.sizeX = to_I32( _clipRect.getWidth() );
    clipRect.sizeY = to_I32( _clipRect.getHeight() );

    if (!_matrixValid)
    {
        updateMatrix();
    }

    const glm::mat4 modelViewProjectionMatrix = _owner->getViewProjectionMatrix() * _matrix;

    const int pass_count = _effect ? _effect->getPassCount() : 1;

    Divide::U32 pos = 0u;
    Divide::GenericDrawCommand drawCmd{};
    drawCmd._sourceBuffers = &_gvd->_handle;
    drawCmd._sourceBuffersCount = 1u;

    for (int pass = 0; pass < pass_count; ++pass)
    {
        if (_effect)
        {
            _effect->performPreRenderFunctions(pass);
        }

        for (const BatchInfo& currentBatch : _batches)
        {
            if ( currentBatch.vertexCount == 0u )
            {
                continue;
            }

            _owner->bindDefaultState( currentBatch.clip, d_blendMode, modelViewProjectionMatrix );

            if (currentBatch.texture != Divide::INVALID_HANDLE<Divide::Texture> )
            {
                auto cmd = GFX::EnqueueCommand<GFX::BindShaderResourcesCommand>( *cmdBuffer );

                DescriptorSetBinding& binding = AddBinding( *cmd, PerDrawSlot::TEX_0, ShaderStageVisibility::FRAGMENT );
                Set( binding._data, currentBatch.texture, _sampler );
            }

            drawCmd._cmd.baseVertex = pos;
            drawCmd._cmd.vertexCount = currentBatch.vertexCount;

            GFX::EnqueueCommand( *cmdBuffer, GFX::DrawCommand{ drawCmd });

            pos += currentBatch.vertexCount;
        }
    }

    if (_effect)
    {
        _effect->performPostRenderFunctions();
    }
}

void DVDGeometryBuffer::appendGeometry(const Vertex* const vbuff, uint vertex_count)
{
    performBatchManagement();

    _batches.back().vertexCount += vertex_count;

    DVDVertex vd{};
    const Vertex* vs = vbuff;
    for ( uint i = 0u; i < vertex_count; ++i, ++vs )
    {
        // copy vertex info the buffer, converting from CEGUI::Vertex to something directly usable by the rendering API as needed.
        vd.tex[0] = vs->tex_coords.d_x;
        vd.tex[1] = vs->tex_coords.d_y;
        vd.colour[0] = vs->colour_val.getRed();
        vd.colour[1] = vs->colour_val.getGreen();
        vd.colour[2] = vs->colour_val.getBlue();
        vd.colour[3] = vs->colour_val.getAlpha();
        vd.position[0] = vs->position.d_x;
        vd.position[1] = vs->position.d_y;
        vd.position[2] = vs->position.d_z;
        _vertices.push_back( vd );
    }

    _uploadState.markChanged();
}

void DVDGeometryBuffer::reset()
{
    _batches.clear();
    _vertices.clear();
    _activeTexture = nullptr;

    _uploadState.markChanged();
}

void DVDGeometryBuffer::createBuffer() const
{
    using namespace Divide;

    thread_local size_t BUFFER_IDX = 0u;

    _gvd = _owner->context().newGPUBuffer( Config::MAX_FRAMES_IN_FLIGHT + 1u, Util::StringFormat( "CEGUI_VB_{}", BUFFER_IDX++ ).c_str() );

    // No initial data: the backends would copy a whole slot of it, which is more than the vertices that exist
    GPUBuffer::SetBufferParams params = {};
    params._elementCount = _uploadState.capacity();
    params._elementSize = sizeof( DVDVertex );
    params._updateFrequency = BufferUpdateFrequency::OFTEN;
    params._usageType = BufferUsageType::VERTEX_BUFFER;
    params._bindIdx = 0u;

    // Draws only read slots written by uploadVertices, which locks what it writes
    const BufferLock lock = _gvd->setBuffer( params );
    DIVIDE_UNUSED( lock );
}

void DVDGeometryBuffer::uploadVertices() const
{
    using namespace Divide;

    const U32 vertexCount = to_U32( _vertices.size() );
    const GeometryUploadState::Upload upload = _uploadState.next( vertexCount, GFXDevice::FrameCount() );
    if ( !upload._isNeeded )
    {
        return;
    }

    if ( upload._advancesRing )
    {
        // Every draw and lock that points at these has been submitted. The GPU may still be reading them, but both
        // backends hold on to the memory of a destroyed buffer until it is done.
        _replacedBuffers.clear();
    }
    if ( upload._needsNewBuffer )
    {
        if ( !upload._advancesRing )
        {
            // An earlier view of this frame recorded a draw and a lock that point at the buffer
            _replacedBuffers.push_back( MOV( _gvd ) );
        }
        createBuffer();
    }
    if ( upload._advancesRing )
    {
        _gvd->incQueue();
    }

    // updateBuffer only reads from the pointer
    const bufferPtr data = const_cast<DVDVertex*>( _vertices.data() );
    _owner->memCmd()->_bufferLocks.push_back( _gvd->updateBuffer( 0u, vertexCount, data ) );
}

void DVDGeometryBuffer::performBatchManagement()
{
    Divide::Handle<Divide::Texture> tex = _activeTexture ? _activeTexture->getDVDTexture() : Divide::INVALID_HANDLE<Divide::Texture>;

    // create a new batch if there are no batches yet, or if the active texture differs from that used by the current batch.
    if ( _batches.empty() ||
         tex != _batches.back().texture ||
         _clippingActive != _batches.back().clip )
    {
        _batches.emplace_back(BatchInfo
        {
            .texture = tex,
            .vertexCount = 0,
            .clip = _clippingActive
        });
    }
}

const glm::mat4& DVDGeometryBuffer::getMatrix() const
{
    if ( !_matrixValid )
    {
        updateMatrix();
    }

    return _matrix;
}

void DVDGeometryBuffer::updateMatrix() const
{
    glm::mat4& modelMatrix = _matrix;
    modelMatrix = glm::mat4( 1.f );

    const glm::vec3 final_trans( _translation.d_x + _pivot.d_x,
                                 _translation.d_y + _pivot.d_y,
                                 _translation.d_z + _pivot.d_z );

    modelMatrix = glm::translate( modelMatrix, final_trans );

    const glm::quat rotationQuat = glm::quat( _rotation.d_w, _rotation.d_x, _rotation.d_y, _rotation.d_z );
    const glm::mat4 rotation_matrix = glm::mat4_cast( rotationQuat );

    modelMatrix = modelMatrix * rotation_matrix;

    const glm::vec3 transl = glm::vec3( -_pivot.d_x, -_pivot.d_y, -_pivot.d_z );
    const glm::mat4 translMatrix = glm::translate( glm::mat4( 1.f ), transl );
    modelMatrix = modelMatrix * translMatrix;

    _matrixValid = true;
}

} // End of  CEGUI namespace section

