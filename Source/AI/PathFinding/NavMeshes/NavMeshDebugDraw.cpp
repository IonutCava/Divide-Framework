// With huge thanks to:
//    Mikko Mononen http://groups.google.com/group/recastnavigation
// And thanks to  Daniel Buckmaster, 2011 for his
// T3D 1.1 implementation of Recast's DebugUtils.



#include "Headers/NavMeshDebugDraw.h"

#include "Platform/Video/Headers/GFXDevice.h"
#include "Platform/Video/Headers/IMPrimitive.h"
#include "Platform/Video/Headers/RenderStateBlock.h"
#include "Platform/Video/Shaders/Headers/ShaderProgram.h"

namespace Divide::AI::Navigation {

NavMeshDebugDraw::NavMeshDebugDraw(GFXDevice& context) noexcept
    : _context(context)
{
}

NavMeshDebugDraw::~NavMeshDebugDraw()
{
    if (_primitive && !_context.destroyIMP(_primitive) )
    {
        DebugBreak();
    }
}

void NavMeshDebugDraw::paused(const bool state) noexcept {
    _paused = state;
}

void NavMeshDebugDraw::depthMask(const bool state) noexcept {
    _depthMask = state;
}

void NavMeshDebugDraw::beginBatch() {
    _batchActive = false;
    if (_paused) {
        return;
    }

    if (!_primitive) {
        _dirty.store(true, std::memory_order_release);
        _primitive = _context.newIMP("NavMesh Debug Draw");

        PipelineDescriptor pipeDesc{};
        pipeDesc._stateBlock._cullMode = CullMode::NONE;
        pipeDesc._stateBlock._depthTestEnabled = _depthMask;
        pipeDesc._stateBlock._depthWriteEnabled = false;
        pipeDesc._shaderProgramHandle = _context.imShaders()->imWorldShaderNoTexture();
        // Debug colours carry a translucent alpha
        BlendingSettings& blend = pipeDesc._blendStates._settings[to_U8( GFXDevice::ScreenTargets::ALBEDO )];
        blend.enabled( true );
        blend.blendSrc( BlendProperty::SRC_ALPHA );
        blend.blendDest( BlendProperty::INV_SRC_ALPHA );
        blend.blendOp( BlendOperation::ADD );
        // Adds to the alpha: see overlayAlpha.cmn
        blend.blendSrcAlpha( BlendProperty::ONE );
        blend.blendDestAlpha( BlendProperty::ONE );
        blend.blendOpAlpha( BlendOperation::ADD );
        _primitive->setPipelineDescriptor(pipeDesc);
    }

    DIVIDE_ASSERT(_primitive != nullptr);

    // Latch and clear atomically: a setDirty() that lands after this point is kept for the next batch
    if (_dirty.exchange(false, std::memory_order_acq_rel)) {
        _batchActive = true;
        _primitive->beginBatch(true, 1024, 1);
    }
}

void NavMeshDebugDraw::endBatch() {
    if (!_batchActive) {
        return;
    }

    _batchActive = false;
    if (_primitive) {
        _primitive->endBatch();
    }
}

void NavMeshDebugDraw::begin(const duDebugDrawPrimitives prim, F32 size) {
    DIVIDE_UNUSED( size );

    if (!_batchActive || !_primitive) {
        return;
    }

    switch (prim)
    {
        default:
        case DU_DRAW_QUADS:
            DIVIDE_UNEXPECTED_CALL();
        case DU_DRAW_TRIS:
            _primType = PrimitiveTopology::TRIANGLES;
            break;
        case DU_DRAW_POINTS:
            _primType = PrimitiveTopology::POINTS;
            break;
        case DU_DRAW_LINES:
            _primType = PrimitiveTopology::LINES;
            break;
    }

    _primitive->attribute4f(to_base(AttribLocation::COLOR), FColour4(1.0f, 1.0f, 1.0f, 0.5f));
    // The immediate-mode vertex shader always consumes the GENERIC (line width) input, so it must be part of the vertex format
    _primitive->attribute2f(to_base(AttribLocation::GENERIC), float2(1.f, 1.f));
    _primitive->begin(_primType);
}

void NavMeshDebugDraw::vertex(const F32 x, const F32 y, const F32 z,
                              U32 colour) {
    if (!_batchActive || !_primitive) {
        return;
    }
    if (_overrideColour) {
        colour = _colour;
    }

    UColour4 colourVec;
    rcCol(colour, colourVec.r, colourVec.g, colourVec.b, colourVec.a);
    colourVec.a = 64;

    _primitive->attribute4f(to_base(AttribLocation::COLOR), Util::ToFloatColour(colourVec));
    _primitive->vertex(x, y, z);
}

void NavMeshDebugDraw::end() {
    if (_batchActive && _primitive) {
        _primitive->end();
    }
}

void NavMeshDebugDraw::toCommandBuffer( GFX::CommandBuffer& bufferInOut, GFX::MemoryBarrierCommand& memCmdInOut ) const
{
    if (!_paused && _primitive) {
        _primitive->getCommandBuffer(bufferInOut, memCmdInOut);
    }
}

void NavMeshDebugDraw::overrideColour(const U32 col) noexcept {
    _overrideColour = true;
    _colour = col;
}

}  // namespace Divide::AI::Navigation
