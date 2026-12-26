/*
Copyright (c) 2018-2026 DIVIDE-Studio
Copyright (c) 2009-2026 Ionut Cava

This file is part of DIVIDE Framework.

Permission is hereby granted, free of charge, to any person obtaining a copy
of this software
and associated documentation files (the "Software"), to deal in the Software
without restriction,
including without limitation the rights to use, copy, modify, merge, publish,
distribute, sublicense,
and/or sell copies of the Software, and to permit persons to whom the
Software is furnished to do so,
subject to the following conditions:

The above copyright notice and this permission notice shall be included in
all copies or substantial portions of the Software.

THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
IMPLIED,
INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY, FITNESS FOR A
PARTICULAR PURPOSE AND NONINFRINGEMENT.
IN NO EVENT SHALL THE AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM,
DAMAGES OR OTHER LIABILITY,
WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM, OUT OF OR
IN CONNECTION WITH THE SOFTWARE
OR THE USE OR OTHER DEALINGS IN THE SOFTWARE.

*/

#pragma once
#ifndef DVD_GFX_COMMAND_INL_
#define DVD_GFX_COMMAND_INL_

#include "CommandBuffer.h"
#include "ClipPlanes.h"
#include "DescriptorSetsFwd.h"
#include "GenericDrawCommand.h"
#include "PushConstants.h"
#include "Platform/Video/Textures/Headers/Texture.h"
#include "Platform/Video/Buffers/RenderTarget/Headers/RenderTarget.h"
#include "Platform/Video/Buffers/VertexBuffer/Headers/BufferLocks.h"
#include "Platform/Video/Headers/DescriptorSets.h"
#include "Rendering/Camera/Headers/CameraSnapshot.h"
#include "Utility/Headers/TextLabel.h"

struct ImDrawData;

namespace Divide {
class Pipeline;
class ShaderBuffer;

namespace GFX {

DEFINE_COMMAND_BEGIN(BindPipelineCommand, CommandType::BIND_PIPELINE);
    const Pipeline* _pipeline = nullptr;
    /// Optional failure flag for a standalone bind. Must outlive command execution.
    std::atomic_bool* _bindFailure{ nullptr };
DEFINE_COMMAND_END(BindPipelineCommand);

DEFINE_COMMAND_BEGIN(SendPushConstantsCommand, CommandType::SEND_PUSH_CONSTANTS);
    UniformData* _uniformData = nullptr;
    PushConstantsStruct _fastData{};
DEFINE_COMMAND_END(SendPushConstantsCommand);

DEFINE_COMMAND_BEGIN(DrawCommand, CommandType::DRAW_COMMANDS);
    DrawCommand() {}
    DrawCommand(GenericDrawCommand& cmd) { _drawCommands.push_back(cmd); }
    DrawCommand(GenericDrawCommand&& cmd) { _drawCommands.emplace_back(MOV(cmd)); }
    DrawCommand(GenericDrawCommandContainer& cmds) : _drawCommands(cmds) {}
    DrawCommand(GenericDrawCommandContainer&& cmds) : _drawCommands(MOV(cmds)) {}

    GenericDrawCommandContainer _drawCommands;
DEFINE_COMMAND_END(DrawCommand);

DEFINE_COMMAND_BEGIN(SetViewportCommand, CommandType::SET_VIEWPORT);
    Rect<I32> _viewport;
DEFINE_COMMAND_END(SetViewportCommand);

DEFINE_COMMAND_BEGIN(PushViewportCommand, CommandType::PUSH_VIEWPORT);
    Rect<I32> _viewport;
DEFINE_COMMAND_END(PushViewportCommand);

DEFINE_COMMAND(PopViewportCommand, CommandType::POP_VIEWPORT);

DEFINE_COMMAND_BEGIN(BeginRenderPassCommand, CommandType::BEGIN_RENDER_PASS);
    RenderTargetID _target{ INVALID_RENDER_TARGET_ID };
    RTDrawDescriptor _descriptor{};
    RTClearDescriptor _clearDescriptor{};
    Str<64> _name{};
DEFINE_COMMAND_END(BeginRenderPassCommand);

DEFINE_COMMAND_BEGIN(EndRenderPassCommand, CommandType::END_RENDER_PASS);
    RTTransitionMask _transitionMask = {true, true, true, true, true};
DEFINE_COMMAND_END(EndRenderPassCommand);

DEFINE_COMMAND_BEGIN(BeginGPUQueryCommand, CommandType::BEGIN_GPU_QUERY);
    U32 _queryMask{ 0u };
DEFINE_COMMAND_END(BeginGPUQueryCommand);

DEFINE_COMMAND_BEGIN(EndGPUQueryCommand, CommandType::END_GPU_QUERY);
    QueryResults* _resultContainer{nullptr};
    bool _waitForResults{false};
DEFINE_COMMAND_END(EndGPUQueryCommand);

DEFINE_COMMAND_BEGIN(BlitRenderTargetCommand, CommandType::BLIT_RT);
    RenderTargetID _source{ INVALID_RENDER_TARGET_ID };
    RenderTargetID _destination{ INVALID_RENDER_TARGET_ID };
    RTBlitParams _params{};
DEFINE_COMMAND_END(BlitRenderTargetCommand);

DEFINE_COMMAND_BEGIN(CopyTextureCommand, CommandType::COPY_TEXTURE);
    Handle<Texture> _source{ INVALID_HANDLE<Texture> };
    Handle<Texture> _destination{ INVALID_HANDLE<Texture> };
    U8 _sourceMSAASamples{ 0u };
    U8 _destinationMSAASamples{ 0u };
    CopyTexParams _params;
DEFINE_COMMAND_END(CopyTextureCommand);

DEFINE_COMMAND_BEGIN( ReadTextureCommand, CommandType::READ_TEXTURE );
    Handle<Texture> _texture{ INVALID_HANDLE<Texture> };
    PixelAlignment _pixelPackAlignment{};
    U8 _mipLevel{0u};
    /// Vulkan calls this from the main thread a few frames later, once the GPU has copied the texture, or never if the window closes first
    DELEGATE_STD<void, const ImageReadbackData&> _callback;
DEFINE_COMMAND_END( ReadTextureCommand );

DEFINE_COMMAND_BEGIN(ClearTextureCommand, CommandType::CLEAR_TEXTURE);
    Handle<Texture> _texture{ INVALID_HANDLE<Texture> };
    /// r = depth, g = stencil if target is a depth(+stencil) attachment
    UColour4 _clearColour;
    SubRange _layerRange{ 0u, ALL_LAYERS };
    U8 _mipLevel{ 0u };
DEFINE_COMMAND_END(ClearTextureCommand);

DEFINE_COMMAND_BEGIN(ComputeMipMapsCommand, CommandType::COMPUTE_MIPMAPS);
    Handle<Texture> _texture{ INVALID_HANDLE<Texture> };
    SubRange _layerRange{ 0u, 1u };
    SubRange _mipRange{ 0u, ALL_MIPS };
    ImageUsage _usage{ ImageUsage::COUNT };
DEFINE_COMMAND_END(ComputeMipMapsCommand);

DEFINE_COMMAND_BEGIN(SetScissorCommand, CommandType::SET_SCISSOR);
    Rect<I32> _rect;
DEFINE_COMMAND_END(SetScissorCommand);

DEFINE_COMMAND_BEGIN(SetCameraCommand, CommandType::SET_CAMERA);
    CameraSnapshot _cameraSnapshot;
DEFINE_COMMAND_END(SetCameraCommand);

DEFINE_COMMAND_BEGIN(PushCameraCommand, CommandType::PUSH_CAMERA);
    CameraSnapshot _cameraSnapshot;
DEFINE_COMMAND_END(PushCameraCommand);

DEFINE_COMMAND(PopCameraCommand, CommandType::POP_CAMERA);

/// The view's camera from the previous frame, for motion vectors. Each player's view needs its own.
DEFINE_COMMAND_BEGIN(SetPreviousViewProjectionCommand, CommandType::SET_PREVIOUS_VIEW_PROJECTION);
    mat4<F32> _viewProjectionMatrix;
DEFINE_COMMAND_END(SetPreviousViewProjectionCommand);

DEFINE_COMMAND_BEGIN(SetClipPlanesCommand, CommandType::SET_CLIP_PLANES);
    FrustumClipPlanes _clippingPlanes;
DEFINE_COMMAND_END(SetClipPlanesCommand);

DEFINE_COMMAND_BEGIN(BindShaderResourcesCommand, CommandType::BIND_SHADER_RESOURCES);
    ResourceBindingHandle _resources{};
    DescriptorSet _set{};
    DescriptorSetUsage _usage{ DescriptorSetUsage::COUNT };
DEFINE_COMMAND_END(BindShaderResourcesCommand);

// The slot's type picks the command's descriptor set, so a command can't mix slots from different sets.
template<DescriptorSlot Slot>
[[nodiscard]] DescriptorSetBinding& AddBinding( BindShaderResourcesCommand& cmdInOut, const Slot slot, const ShaderStageVisibility stageVisibility )
{
    constexpr DescriptorSetUsage usage = UsageOf( Slot{} );
    DIVIDE_ASSERT( cmdInOut._usage == DescriptorSetUsage::COUNT || cmdInOut._usage == usage,
                   "AddBinding: all bindings of a BindShaderResourcesCommand must use the same descriptor set!" );
    cmdInOut._usage = usage;
    return Divide::Detail::AddBindingAtSlot( cmdInOut._set, to_base( slot ), to_U16( stageVisibility ) );
}

[[nodiscard]] inline DescriptorSet EffectiveBindings( const BindShaderResourcesCommand& cmd )
{
    return ComposeResourceBindings( cmd._resources, cmd._set );
}

[[nodiscard]] inline bool SameBindings( const BindShaderResourcesCommand& lhs, const BindShaderResourcesCommand& rhs )
{
    return lhs._usage == rhs._usage &&
           (lhs._resources == rhs._resources
               ? EqualActiveBindings( lhs._set, rhs._set )
               : EqualComposedBindings( lhs._resources, lhs._set, rhs._resources, rhs._set ));
}

DEFINE_COMMAND_BEGIN(BeginDebugScopeCommand, CommandType::BEGIN_DEBUG_SCOPE);
    Str<64> _scopeName;
    U32 _scopeId{ U32_MAX };
DEFINE_COMMAND_END(BeginDebugScopeCommand);

DEFINE_COMMAND(EndDebugScopeCommand, CommandType::END_DEBUG_SCOPE);

DEFINE_COMMAND_BEGIN(AddDebugMessageCommand, CommandType::ADD_DEBUG_MESSAGE);
    Str<64> _msg;
    U32 _msgId{ U32_MAX };
DEFINE_COMMAND_END(AddDebugMessageCommand);

/// Times one region per frame and a part of it, on the queue that runs them. GFXDevice::readRegionTiming() returns the result.
DEFINE_COMMAND_BEGIN(RegionTimestampCommand, CommandType::REGION_TIMESTAMP);
    U32 _tag{ 0u }; ///< Identifies the region in its result
    RegionPoint _point{ RegionPoint::BEGIN };
DEFINE_COMMAND_END(RegionTimestampCommand);

/// Compute work that may run on another queue, next to the frame's graphics work. Decision 0076 states the rules.
DEFINE_COMMAND_BEGIN(BeginAsyncComputeCommand, CommandType::BEGIN_ASYNC_COMPUTE);
    Str<64> _scopeName;
DEFINE_COMMAND_END(BeginAsyncComputeCommand);

DEFINE_COMMAND(EndAsyncComputeCommand, CommandType::END_ASYNC_COMPUTE);

/// Graphics work after this command sees the results of the frame's async compute regions
DEFINE_COMMAND(WaitAsyncComputeCommand, CommandType::WAIT_ASYNC_COMPUTE);

DEFINE_COMMAND_BEGIN(DispatchShaderTaskCommand, CommandType::DISPATCH_SHADER_TASK);
    uint3 _workGroupSize;
    /// Optional count of compute dispatches issued to the API. Must outlive command execution.
    std::atomic_uint* _issuedCount{ nullptr };
    void noteIssued() const noexcept
    {
        if ( _issuedCount != nullptr )
        {
            _issuedCount->fetch_add( 1u, std::memory_order_relaxed );
        }
    }
DEFINE_COMMAND_END(DispatchShaderTaskCommand);

DEFINE_COMMAND_BEGIN(MemoryBarrierCommand, CommandType::MEMORY_BARRIER);
    BufferLocks _bufferLocks;
    TextureLayoutChanges _textureLayoutChanges;
DEFINE_COMMAND_END(MemoryBarrierCommand);

DEFINE_COMMAND_BEGIN(ReadBufferDataCommand, CommandType::READ_BUFFER_DATA);
    ShaderBuffer* _buffer{ nullptr };
    std::pair<bufferPtr, size_t> _target { nullptr, 0u };
    /// Optional. Set once the target holds the data. Must outlive the readback, as the target does.
    std::atomic_bool* _completed{ nullptr };
    U32           _offsetElementCount{ 0 };
    U32           _elementCount{ 0 };
    U16           _queueIndex{ U16_MAX };
DEFINE_COMMAND_END(ReadBufferDataCommand);

DEFINE_COMMAND_BEGIN(ClearBufferDataCommand, CommandType::CLEAR_BUFFER_DATA);
    ShaderBuffer* _buffer{ nullptr };
    U32           _offsetElementCount{ 0 };
    U32           _elementCount{ 0 };
    U16           _queueIndex{ U16_MAX };
DEFINE_COMMAND_END(ClearBufferDataCommand);

}; //namespace GFX
}; //namespace Divide

#endif //DVD_GFX_COMMAND_INL_
