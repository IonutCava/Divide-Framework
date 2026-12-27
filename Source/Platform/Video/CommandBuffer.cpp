// Copyright (c) 2026 DIVIDE-Studio

#include "Headers/CommandBuffer.h"
#include "Headers/CommandBufferPool.h"

#include "Core/Memory/Headers/AllocationTracker.h"
#include "Core/Resources/Headers/ResourceCache.h"
#include "Platform/Video/Headers/GFXDevice.h"
#include "Platform/Video/Headers/Pipeline.h"
#include "Platform/Video/Buffers/VertexBuffer/Headers/GPUBuffer.h"
#include "Platform/Video/Buffers/ShaderBuffer/Headers/ShaderBuffer.h"
#include "Platform/Video/Textures/Headers/Texture.h"

#include "Utility/Headers/Localization.h"

#include <bit>

namespace Divide::GFX
{

namespace
{
    using DestroyFunction = void ( * )( CommandBase& ) noexcept;
    using CopyFunction = void ( * )( const CommandBase&, CommandBuffer& );

    template<CommandType Type>
    void DestroyAs( CommandBase& command ) noexcept
    {
        std::destroy_at( static_cast<MapToDataType<Type>*>( &command ) );
    }

    template<CommandType Type>
    void CopyAs( const CommandBase& command, CommandBuffer& destination )
    {
        destination.add( static_cast<const MapToDataType<Type>&>( command ) );
    }

    template<size_t... Indices>
    consteval auto DestroyTable( std::index_sequence<Indices...> )
    {
        static_assert( ( ( alignof( MapToDataType<static_cast<CommandType>( Indices )> ) <= Config::CommandMemory::ALIGNMENT ) && ... ) );
        static_assert( ( ( sizeof( MapToDataType<static_cast<CommandType>( Indices )> ) <= Config::CommandMemory::MAX_COMMAND_CHUNK_BYTES / 4u ) && ... ) );
        return std::array<DestroyFunction, sizeof...( Indices )>{
            ( std::is_trivially_destructible_v<MapToDataType<static_cast<CommandType>( Indices )>>
                ? nullptr : &DestroyAs<static_cast<CommandType>( Indices )> )...
        };
    }

    template<size_t... Indices>
    consteval auto CopyTable( std::index_sequence<Indices...> )
    {
        return std::array<CopyFunction, sizeof...( Indices )>{
            &CopyAs<static_cast<CommandType>( Indices )>...
        };
    }

    constexpr auto destroyFunctions = DestroyTable( std::make_index_sequence<to_base( CommandType::COUNT )>{} );
    constexpr auto copyFunctions = CopyTable( std::make_index_sequence<to_base( CommandType::COUNT )>{} );

    void DestroyCommand( CommandBase*& command ) noexcept
    {
        if ( const DestroyFunction destroy = destroyFunctions[to_base( command->type() )]; destroy != nullptr )
        {
            destroy( *command );
        }
        command = nullptr;
    }

    [[nodiscard]] FORCE_INLINE bool ShouldSkipBatch( const CommandType type ) noexcept
    {
        switch ( type )
        {
            case CommandType::BEGIN_DEBUG_SCOPE:
            case CommandType::END_DEBUG_SCOPE:
            case CommandType::ADD_DEBUG_MESSAGE:
                return true;
            default: break;
        }
        return false;
    }

    [[nodiscard]] inline bool RemoveEmptyDrawCommands( GenericDrawCommandContainer& commands )
    {
        return dvd_erase_if( commands, []( const GenericDrawCommand& cmd ) noexcept
        {
            return cmd._drawCount == 0u ||
                   (!isEnabledOption( cmd, CmdRenderOptions::RENDER_INDIRECT ) && cmd._cmd.instanceCount == 0u);
        } );
    }

    /// Sorts draws by offset and joins each one that continues the range of the draw before it
    void JoinDrawsByOffset( GenericDrawCommandContainer& draws )
    {
        PROFILE_SCOPE_AUTO( Profiler::Category::Graphics );

        const auto byOffset = []( const GenericDrawCommand& a, const GenericDrawCommand& b ) noexcept -> bool
        {
            return a._commandOffset < b._commandOffset;
        };

        // The sort is not stable. Direct draws all share offset zero, so skipping it keeps their submission order.
        if ( !eastl::is_sorted( cbegin( draws ), cend( draws ), byOffset ) )
        {
            eastl::sort( begin( draws ), end( draws ), byOffset );
        }

        do
        {
            const size_t drawCount = draws.size();
            for ( size_t previousIndex = 0u, currentIndex = 1u; currentIndex < drawCount; ++currentIndex )
            {
                if ( !BatchDrawCommands( draws[previousIndex], draws[currentIndex] ) )
                {
                    previousIndex = currentIndex;
                }
            }
        }
        while ( RemoveEmptyDrawCommands( draws ) );
    }

    [[nodiscard]] inline bool EraseEmptyCommands( CommandBuffer::CommandList& commands )
    {
        return dvd_erase_if( commands, []( const CommandBase* entry ) noexcept {  return entry == nullptr; } );
    }

    [[nodiscard]] inline bool RemoveEmptyLocks( GFX::MemoryBarrierCommand* memCmd )
    {
        bool ret = false;
        if ( dvd_erase_if( memCmd->_bufferLocks, []( const BufferLock& lock )
                           {
                               return lock._buffer == nullptr || lock._range._length == 0u;
                           } ) )
        {
            ret = true;
        }

        if (dvd_erase_if( memCmd->_textureLayoutChanges, []( const TextureLayoutChange& lock )
                        {
                            return lock._sourceLayout == lock._targetLayout || lock._targetView._srcTexture == nullptr;
                        } ) )
        {
            ret = true;
        }

        return ret;
    }
}; //namespace

    void ResetCommandBufferQueue( CommandBufferQueue& queue )
    {
        for (CommandBufferQueue::Entry& entry : queue._commandBuffers)
        {
            if (entry._owning)
            {
                DeallocateCommandBuffer( entry._buffer );
            }
        }

        queue._commandBuffers.clear();
    }

    void AddCommandBufferToQueue( CommandBufferQueue& queue, const Handle<GFX::CommandBuffer>& commandBuffer )
    {
        queue._commandBuffers.emplace_back(
        CommandBufferQueue::Entry
        {
            ._buffer = commandBuffer,
            ._owning = false
        });
    }  
    
    void AddCommandBufferToQueue( CommandBufferQueue& queue, Handle<GFX::CommandBuffer>&& commandBuffer )
    {
        queue._commandBuffers.emplace_back(
        CommandBufferQueue::Entry
        {
            ._buffer = MOV(commandBuffer),
            ._owning = true
        });
    }

    CommandBuffer::~CommandBuffer()
    {
        clear();
    }

    void CommandBuffer::updateChunkHint() noexcept
    {
        if ( _acquiredBytes > 0u )
        {
            _nextChunkBytes = std::bit_ceil( std::clamp( _acquiredBytes,
                Config::CommandMemory::MIN_COMMAND_CHUNK_BYTES, Config::CommandMemory::MAX_COMMAND_CHUNK_BYTES ) );
        }
    }

    void* CommandBuffer::acquireChunk( const size_t bytes )
    {
        const size_t chunkBytes = std::max( _nextChunkBytes, std::bit_ceil( bytes ) );
        if ( _chunks.size() == _chunks.capacity() )
        {
            _chunks.reserve( std::max<size_t>( 1u, _chunks.capacity() * 2u ) );
        }
        auto* storage = static_cast<std::byte*>( CommandMemory::Acquire( chunkBytes ) );
        _chunks.push_back( { storage, chunkBytes } );
        _cursor = storage + bytes;
        _chunkEnd = storage + chunkBytes;
        _acquiredBytes += chunkBytes;
        _nextChunkBytes = std::min( chunkBytes * 2u, Config::CommandMemory::MAX_COMMAND_CHUNK_BYTES );
        return storage;
    }

    void CommandBuffer::clear()
    {
        for (CommandBase*& cmd : _commands)
        {
            if (cmd != nullptr)
            {
                DestroyCommand( cmd );
            }
        }

        _commands.clear();
        updateChunkHint();
        for ( const Chunk& chunk : _chunks )
        {
            CommandMemory::Release( chunk._data, chunk._bytes );
        }
        _chunks.clear();
        _cursor = _chunkEnd = nullptr;
        _acquiredBytes = 0u;

        _batched = true;
    }

    void CommandBuffer::clear( const char* name, const size_t reservedCmdCount )
    {
        clear();
        _name = name;
        if ( _commands.capacity() < reservedCmdCount )
        {
            _commands.reserve( reservedCmdCount );
        }
    }

    void CommandBuffer::add( const CommandBuffer& other )
    {
        add( other, 0u, other._commands.size() );
    }

    void CommandBuffer::add( const CommandBuffer& other, const size_t first, const size_t count )
    {
        PROFILE_SCOPE_AUTO( Profiler::Category::Graphics );

        if ( !DIVIDE_ASSERT( this != &other && first <= other._commands.size() &&
                            count <= other._commands.size() - first, "Invalid command-buffer range" ) )
        {
            return;
        }
        _commands.reserve( _commands.size() + count );

        for ( size_t i = first; i < first + count; ++i )
        {
            copyFunctions[to_base( other._commands[i]->type() )]( *other._commands[i], *this );
        }
        _batched = false;
    }

    void CommandBuffer::add( Handle<CommandBuffer> other )
    {
        if(other != INVALID_HANDLE<GFX::CommandBuffer> )
        {
            GFX::CommandBuffer* buf = Get(other);
            if (buf != nullptr )
            {
                add( *buf );
            }
        }
    }

    void CommandBuffer::insert( CommandBuffer&& other, const size_t position )
    {
        if ( this == &other || position > _commands.size() )
        {
            DIVIDE_UNEXPECTED_CALL_MSG( "Invalid command-buffer insertion" );
        }
        _commands.reserve( _commands.size() + other._commands.size() );
        _chunks.reserve( _chunks.size() + other._chunks.size() );
        _commands.insert( _commands.begin() + position, other._commands.begin(), other._commands.end() );
        other.updateChunkHint();
        _chunks.insert( _chunks.end(), other._chunks.begin(), other._chunks.end() );
        _acquiredBytes += other._acquiredBytes;
        other._chunks.clear();
        other._cursor = other._chunkEnd = nullptr;
        other._acquiredBytes = 0u;
        other._commands.clear();
        _batched = false;
        other._batched = false;
    }

    void CommandBuffer::batch()
    {
        if ( _batched ) [[unlikely]]
        {
            return;
        }

        const Memory::ScopedAllocationTag allocationTag{ Memory::AllocationPhase::COMMAND_BATCHING };
        PROFILE_SCOPE_AUTO( Profiler::Category::Graphics );

        clean();

        CommandBase* prevCommand = nullptr;
        do
        {
            PROFILE_SCOPE( "TRY_MERGE_LOOP", Profiler::Category::Graphics );

            bool tryMerge = true;
            while ( tryMerge )
            {
                tryMerge = false;
                prevCommand = nullptr;
                CommandType prevType = CommandType::COUNT;

                // Joining after every merge would sort the growing list once per command
                bool hasUnjoinedDraws = false;
                const auto joinGatheredDraws = [&prevCommand, &hasUnjoinedDraws]()
                {
                    if ( hasUnjoinedDraws )
                    {
                        JoinDrawsByOffset( prevCommand->As<DrawCommand>()->_drawCommands );
                        hasUnjoinedDraws = false;
                    }
                };

                for ( CommandBase*& cmd : _commands )
                {
                    if ( cmd == nullptr || ShouldSkipBatch( cmd->type() ) )
                    {
                        continue;
                    }

                    PROFILE_SCOPE( "TRY_MERGE_LOOP_STEP", Profiler::Category::Graphics );

                    if ( prevCommand != nullptr &&
                         prevType == cmd->type() &&
                         TryMergeCommands( cmd->type(), prevCommand, cmd ) )
                    {
                        DestroyCommand( cmd );
                        tryMerge         = true;
                        hasUnjoinedDraws = hasUnjoinedDraws || prevType == CommandType::DRAW_COMMANDS;
                    }
                    else
                    {
                        joinGatheredDraws();
                        prevType = cmd->type();
                        prevCommand = cmd;
                    }
                }
                joinGatheredDraws();
            }
        }
        while ( EraseEmptyCommands( _commands ) );

        // If we don't have any actual work to do, clear everything
        bool hasWork = false;
        for ( CommandBase* cmd : _commands )
        {
            if ( hasWork )
            {
                break;
            }

            switch ( cmd->type() )
            {
                case CommandType::BEGIN_RENDER_PASS:
                case CommandType::READ_BUFFER_DATA:
                case CommandType::COMPUTE_MIPMAPS:
                case CommandType::CLEAR_BUFFER_DATA:
                case CommandType::DISPATCH_SHADER_TASK:
                case CommandType::BEGIN_ASYNC_COMPUTE:
                case CommandType::END_ASYNC_COMPUTE:
                case CommandType::WAIT_ASYNC_COMPUTE:
                case CommandType::MEMORY_BARRIER:
                case CommandType::DRAW_COMMANDS:
                case CommandType::BIND_SHADER_RESOURCES:
                case CommandType::BLIT_RT:
                case CommandType::SEND_PUSH_CONSTANTS:
                case CommandType::SET_CAMERA:
                case CommandType::PUSH_CAMERA:
                case CommandType::POP_CAMERA:
                case CommandType::SET_PREVIOUS_VIEW_PROJECTION:
                case CommandType::SET_CLIP_PLANES:
                case CommandType::SET_SCISSOR:
                case CommandType::SET_VIEWPORT:
                case CommandType::PUSH_VIEWPORT:
                case CommandType::POP_VIEWPORT:
                {
                    hasWork = true;
                } break;
                case CommandType::READ_TEXTURE:
                {
                    const ReadTextureCommand* crtCmd = cmd->As<ReadTextureCommand>();
                    hasWork = crtCmd->_texture != INVALID_HANDLE<Texture> && crtCmd->_callback;
                } break;
                case CommandType::COPY_TEXTURE:
                {
                    const CopyTextureCommand* crtCmd = cmd->As<CopyTextureCommand>();
                    hasWork = crtCmd->_source != INVALID_HANDLE<Texture> && crtCmd->_destination != INVALID_HANDLE<Texture>;
                }break;
                case CommandType::CLEAR_TEXTURE:
                {
                    const ClearTextureCommand* crtCmd = cmd->As<ClearTextureCommand>();
                    hasWork = crtCmd->_texture != INVALID_HANDLE<Texture>;
                }break;
                case CommandType::BIND_PIPELINE:
                {
                    const BindPipelineCommand* crtCmd = cmd->As<BindPipelineCommand>();
                    hasWork = crtCmd->_pipeline != nullptr && crtCmd->_pipeline->stateHash() != 0u;
                }break;
                default: break;
            };
        }

        if ( hasWork )
        {
            const auto [error, lastCmdIndex, lastCmdType] = validate();
            if ( error != GFX::ErrorType::NONE )
            {
                Console::errorfn( LOCALE_STR( "ERROR_GFX_INVALID_COMMAND_BUFFER" ), GFX::Names::errorType[to_base(error)], lastCmdIndex, lastCmdType, toString().c_str() );
                DIVIDE_UNEXPECTED_CALL_MSG( Util::StringFormat( "GFX::CommandBuffer::batch error [ {} ]: Invalid command buffer. Check error log!", GFX::Names::errorType[to_base( error )] ).c_str() );
            }
        }
        else
        {
            clear();
        }

        _batched = true;
    }

    void CommandBuffer::clean()
    {
        if ( _commands.empty() ) [[unlikely]]
        {
            return;
        }

        PROFILE_SCOPE_AUTO( Profiler::Category::Graphics );
        while( cleanInternal() )
        {
            PROFILE_SCOPE("Clean Loop", Profiler::Category::Graphics);
        }
    }

    bool CommandBuffer::cleanInternal()
    {
        const Pipeline* prevPipeline = nullptr;
        const Rect<I32>* prevScissorRect = nullptr;
        const Rect<I32>* prevViewportRect = nullptr;
        const BindShaderResourcesCommand* prevDescriptorSet = nullptr;

        bool ret = false;

        for ( CommandBase*& cmd : _commands )
        {
            bool erase = false;

            switch ( cmd->type() )
            {
                case CommandType::DRAW_COMMANDS:
                {
                    PROFILE_SCOPE( "Clean Draw Commands", Profiler::Category::Graphics );

                    GenericDrawCommandContainer& cmds = cmd->As<DrawCommand>()->_drawCommands;
                    if ( cmds.size() == 1 )
                    {
                        erase = cmds.begin()->_drawCount == 0u;
                    }
                    else
                    {
                        erase = RemoveEmptyDrawCommands( cmds ) && cmds.empty();
                    }
                } break;
                case CommandType::BEGIN_RENDER_PASS:
                {
                    // A tracked pass needs its own bind result even when it reuses the previous pipeline.
                    if ( cmd->As<BeginRenderPassCommand>()->_descriptor._bindFailure != nullptr )
                    {
                        prevPipeline = nullptr;
                    }
                } break;
                case CommandType::BIND_PIPELINE:
                {
                    PROFILE_SCOPE( "Clean Pipelines", Profiler::Category::Graphics );

                    const auto* bind         = cmd->As<BindPipelineCommand>();
                    const Pipeline* pipeline = bind->_pipeline;
                    if ( bind->_bindFailure != nullptr || prevPipeline == nullptr ||
                         prevPipeline->stateHash() != pipeline->stateHash() )
                    {
                        prevPipeline = pipeline;
                    }
                    else
                    {
                        erase = true;
                    }
                }break;
                case CommandType::SEND_PUSH_CONSTANTS:
                {
                    PROFILE_SCOPE( "Clean Push Constants", Profiler::Category::Graphics );

                    SendPushConstantsCommand* sendPushConstantsCommand = cmd->As<SendPushConstantsCommand>();
                    const auto flags = sendPushConstantsCommand->_fastData.computeFlags();
                    DIVIDE_GPU_ASSERT(flags != PushConstantsStruct::DataFlags::COUNT);
                    if (flags == to_base(PushConstantsStruct::DataFlags::NONE) &&
                       (sendPushConstantsCommand->_uniformData == nullptr || sendPushConstantsCommand->_uniformData->entries().empty()))
                    {
                        erase = true;
                    }
                }break;
                case CommandType::BIND_SHADER_RESOURCES:
                {
                    PROFILE_SCOPE( "Clean Descriptor Sets", Profiler::Category::Graphics );

                    auto bindCmd = cmd->As<BindShaderResourcesCommand>();
                    if ( bindCmd->_usage != DescriptorSetUsage::COUNT && (prevDescriptorSet == nullptr || !SameBindings( *prevDescriptorSet, *bindCmd )) )
                    {
                        prevDescriptorSet = bindCmd;
                    }
                    else
                    {
                        erase = true;
                    }
                }break;
                case CommandType::MEMORY_BARRIER:
                {
                    auto memCmd = cmd->As<MemoryBarrierCommand>();
                    if (RemoveEmptyLocks( memCmd ))
                    {
                        erase = IsEmpty( memCmd->_bufferLocks ) &&
                                IsEmpty( memCmd->_textureLayoutChanges);
                    }
                } break;
                case CommandType::SET_SCISSOR:
                {
                    PROFILE_SCOPE( "Clean Scissor", Profiler::Category::Graphics );

                    const Rect<I32>& scissorRect = cmd->As<SetScissorCommand>()->_rect;
                    if ( prevScissorRect == nullptr || *prevScissorRect != scissorRect )
                    {
                        prevScissorRect = &scissorRect;
                    }
                    else
                    {
                        erase = true;
                    }
                } break;
                case CommandType::READ_BUFFER_DATA:
                {
                    auto readCmd = cmd->As<ReadBufferDataCommand>();
                    erase = readCmd->_buffer == nullptr ||
                            readCmd->_target.first == nullptr ||
                            readCmd->_elementCount == 0u ||
                            readCmd->_target.second == 0u;
                } break;
                case CommandType::SET_VIEWPORT:
                {
                    PROFILE_SCOPE( "Clean Viewport", Profiler::Category::Graphics );

                    const Rect<I32>& viewportRect = cmd->As<SetViewportCommand>()->_viewport;

                    if ( prevViewportRect == nullptr || *prevViewportRect != viewportRect )
                    {
                        prevViewportRect = &viewportRect;
                    }
                    else
                    {
                        erase = true;
                    }
                } break;
                default: break;
            };

            if ( erase )
            {
                DestroyCommand( cmd );
                ret = true;
            }
        }

        {
            PROFILE_SCOPE( "Remove redundant Pipelines", Profiler::Category::Graphics );

            // Remove redundant pipeline changes
            CommandBase** prev = nullptr;
            for ( CommandBase*& cmd : _commands )
            {
                if ( (cmd != nullptr  && cmd->type() == CommandType::BIND_PIPELINE) && // current command is a bind pipeline request 
                     (prev != nullptr && *prev != nullptr && ( *prev )->type() == CommandType::BIND_PIPELINE))
                {
                    DestroyCommand( *prev );
                    ret = true;
                }

                prev = &cmd;
            }
        }

        {
            PROFILE_SCOPE( "Remove invalid commands", Profiler::Category::Graphics );
            if (EraseEmptyCommands( _commands ))
            {
                ret = true;
            }
        }

        return ret;
    }

    // New use cases that emerge from production work should be checked here.
    std::tuple<ErrorType, size_t, std::string_view> CommandBuffer::validate() const
    {
        if constexpr( !Config::ENABLE_GPU_VALIDATION )
        {
            return { ErrorType::NONE, 0u, "" };
        }

        PROFILE_SCOPE_AUTO( Profiler::Category::Graphics );

        PrimitiveTopology activeTopology = PrimitiveTopology::COUNT;
        const Pipeline* activePipeline = nullptr;

        size_t cmdIndex = 0u;
        bool pushedPass = false, pushedQuery = false, hasPipeline = false;

        I32 pushedDebugScope = 0, pushedCamera = 0, pushedViewport = 0;

        for ( CommandBase* cmd : _commands )
        {
            switch ( cmd->type() )
            {
                case CommandType::BEGIN_RENDER_PASS:
                {
                    if ( pushedPass )
                    {
                        return { ErrorType::MISSING_END_RENDER_PASS, cmdIndex, Names::commandType[to_base(cmd->type())] };
                    }
                    pushedPass = true;

                    auto beginRenderPassCmd = cmd->As<GFX::BeginRenderPassCommand>();
                    for ( const auto& it : beginRenderPassCmd->_descriptor._writeLayers )
                    {
                        if ( it._layer._offset == INVALID_INDEX )
                        {
                            return { ErrorType::INVALID_BEGIN_RENDER_PASS, cmdIndex, Names::commandType[to_base(cmd->type())] };
                        }
                    }
                } break;
                case CommandType::END_RENDER_PASS:
                {
                    if ( !pushedPass )
                    {
                        return { ErrorType::MISSING_BEGIN_RENDER_PASS, cmdIndex, Names::commandType[to_base(cmd->type())] };
                    }
                    pushedPass = false;
                } break;
                case CommandType::BEGIN_ASYNC_COMPUTE:
                case CommandType::WAIT_ASYNC_COMPUTE:
                {
                    if ( pushedPass )
                    {
                        return { ErrorType::MISSING_END_RENDER_PASS, cmdIndex, Names::commandType[to_base(cmd->type())] };
                    }
                } break;
                case CommandType::BEGIN_GPU_QUERY:
                {
                    if ( pushedQuery )
                    {
                        return { ErrorType::MISSING_END_GPU_QUERY, cmdIndex, Names::commandType[to_base(cmd->type())] };
                    }
                    pushedQuery = true;
                } break;
                case CommandType::END_GPU_QUERY:
                {
                    if ( !pushedQuery )
                    {
                        return { ErrorType::MISSING_BEGIN_GPU_QUERY, cmdIndex, Names::commandType[to_base(cmd->type())] };
                    }
                    pushedQuery = false;
                } break;
                case CommandType::BEGIN_DEBUG_SCOPE:
                {
                    ++pushedDebugScope;
                } break;
                case CommandType::END_DEBUG_SCOPE:
                {
                    if ( pushedDebugScope == 0 )
                    {
                        return { ErrorType::MISSING_PUSH_DEBUG_SCOPE, cmdIndex, Names::commandType[to_base(cmd->type())] };
                    }
                    --pushedDebugScope;
                } break;
                case CommandType::PUSH_CAMERA:
                {
                    ++pushedCamera;
                }break;
                case CommandType::POP_CAMERA:
                {
                    --pushedCamera;
                }break;
                case CommandType::PUSH_VIEWPORT:
                {
                    ++pushedViewport;
                }break;
                case CommandType::POP_VIEWPORT:
                {
                    --pushedViewport;
                }break;
                case CommandType::BIND_PIPELINE:
                {
                    activePipeline = cmd->As<GFX::BindPipelineCommand>()->_pipeline;
                    activeTopology = activePipeline->descriptor()._primitiveTopology;
                    if ( !pushedPass )
                    {
                        if ( activeTopology != PrimitiveTopology::COMPUTE)
                        {
                            return { ErrorType::INVALID_RENDER_PASS_FOR_PIPELINE, cmdIndex, Names::commandType[to_base(cmd->type())] };
                        }
                    }
                    hasPipeline = true;
                }break;
                case CommandType::DISPATCH_SHADER_TASK:
                {
                    if ( !hasPipeline )
                    {
                        return { ErrorType::MISSING_VALID_PIPELINE, cmdIndex, Names::commandType[to_base(cmd->type())] };
                    }
                    if (activeTopology != PrimitiveTopology::COMPUTE && activeTopology != PrimitiveTopology::MESHLET)
                    {
                        return { ErrorType::INVALID_TASK_TYPE, cmdIndex, Names::commandType[to_base(cmd->type())] };
                    }

                    const uint3& workGroupCount = cmd->As<GFX::DispatchShaderTaskCommand>()->_workGroupSize;
                    if ( workGroupCount.x == 0  )
                    {
                        return { ErrorType::INVALID_DISPATCH_COUNT, cmdIndex, Names::commandType[to_base(cmd->type())] };
                    }

                    if (activeTopology == PrimitiveTopology::COMPUTE )
                    {
                        if (workGroupCount.x > GFXDevice::GetDeviceInformation()._maxWorkgroupCount[0] ||
                            workGroupCount.y > GFXDevice::GetDeviceInformation()._maxWorkgroupCount[1] ||
                            workGroupCount.z > GFXDevice::GetDeviceInformation()._maxWorkgroupCount[2])
                        {
                            return { ErrorType::INVALID_DISPATCH_COUNT, cmdIndex, Names::commandType[to_base(cmd->type())] };
                        }
                    }
                    else 
                    {
                        const ShaderProgram* shader = Get(activePipeline->descriptor()._shaderProgramHandle);
                        if ( shader == nullptr )
                        {
                            return { ErrorType::INVALID_SHADER_PROGRAM, cmdIndex, Names::commandType[to_base(cmd->type())] };
                        }
                        const auto shaderDescriptor = shader->descriptor();

                        bool hasMeshTaskShader = false;
                        for ( const auto& shaderModule : shaderDescriptor._modules)
                        {
                            if (shaderModule._moduleType == ShaderType::TASK)
                            {
                                hasMeshTaskShader = true;
                                break;
                            }
                        }

                        const U32* const limits = hasMeshTaskShader ? GFXDevice::GetDeviceInformation()._meshShading._task._maxWorkgroupCount : GFXDevice::GetDeviceInformation()._meshShading._mesh._maxWorkgroupCount;

                        if (workGroupCount.x > limits[0] || workGroupCount.y > limits[1] || workGroupCount.z > limits[2])
                        {
                            return { ErrorType::INVALID_DISPATCH_COUNT, cmdIndex, Names::commandType[to_base(cmd->type())] };
                        }
                    }
                }break;
                case CommandType::DRAW_COMMANDS:
                {
                    if ( !hasPipeline || activeTopology == PrimitiveTopology::COUNT || activeTopology == PrimitiveTopology::COMPUTE || activeTopology == PrimitiveTopology::MESHLET)
                    {
                        return { ErrorType::MISSING_VALID_PIPELINE, cmdIndex, Names::commandType[to_base(cmd->type())] };
                    }
                }break;
                case CommandType::BIND_SHADER_RESOURCES:
                {
                    const GFX::BindShaderResourcesCommand* resCmd = cmd->As<GFX::BindShaderResourcesCommand>();
                    if ( resCmd->_usage == DescriptorSetUsage::COUNT )
                    {
                        return { ErrorType::INVALID_DESCRIPTOR_SET, cmdIndex, Names::commandType[to_base(cmd->type())] };
                    }
                    for ( const DescriptorSetBinding* binding : ComposeResourceBindingSlots( resCmd->_resources, resCmd->_set ) )
                    {
                        if ( binding != nullptr && binding->_shaderStageVisibility == to_base( ShaderStageVisibility::COUNT ) )
                        {
                            return { ErrorType::INVALID_DESCRIPTOR_SET, cmdIndex, Names::commandType[to_base(cmd->type())] };
                        }
                    }
                }break;
                case CommandType::READ_TEXTURE:
                {
                    const GFX::ReadTextureCommand* crtCmd = cmd->As<GFX::ReadTextureCommand>();
                    if  (crtCmd->_texture == INVALID_HANDLE<Texture>)
                    {
                        return { ErrorType::INVALID_TEXTURE_HANDLE, cmdIndex, Names::commandType[to_base(cmd->type())] };
                    }
                }break;
                case CommandType::CLEAR_TEXTURE:
                {
                    const GFX::ClearTextureCommand* crtCmd = cmd->As<GFX::ClearTextureCommand>();
                    if (crtCmd->_texture == INVALID_HANDLE<Texture>)
                    {
                        return { ErrorType::INVALID_TEXTURE_HANDLE, cmdIndex, Names::commandType[to_base(cmd->type())] };
                    }
                }break;
                case CommandType::COMPUTE_MIPMAPS:
                {
                    const GFX::ComputeMipMapsCommand* crtCmd = cmd->As<GFX::ComputeMipMapsCommand>();
                    if ( crtCmd->_usage == ImageUsage::COUNT )
                    {
                        return { ErrorType::INVALID_IMAGE_USAGE, cmdIndex, Names::commandType[to_base(cmd->type())] };
                    }
                    if (crtCmd->_texture == INVALID_HANDLE<Texture>)
                    {
                        return { ErrorType::INVALID_TEXTURE_HANDLE, cmdIndex, Names::commandType[to_base(cmd->type())] };
                    }
                }break;
                default:
                {
                    // no requirements yet
                }break;
            };

            ++cmdIndex;
        }

        if ( pushedPass )
        {
            return { ErrorType::MISSING_END_RENDER_PASS, cmdIndex, Names::commandType[to_base(CommandType::BEGIN_RENDER_PASS)] };
        }
        if ( pushedDebugScope != 0 )
        {
            return { ErrorType::MISSING_POP_DEBUG_SCOPE, cmdIndex, Names::commandType[to_base(CommandType::BEGIN_DEBUG_SCOPE)] };
        }
        if ( pushedCamera != 0 )
        {
            return { ErrorType::MISSING_POP_CAMERA, cmdIndex, Names::commandType[to_base(CommandType::PUSH_CAMERA)] };
        }
        if ( pushedViewport != 0 )
        {
            return { ErrorType::MISSING_POP_VIEWPORT, cmdIndex, Names::commandType[to_base(CommandType::PUSH_VIEWPORT)] };
        }

        return { ErrorType::NONE, cmdIndex, "" };
    }

    void ToString( const CommandBase& cmd, const CommandType type, I32& crtIndent, string& out )
    {
        const auto append = []( string& target, const string& text, const I32 indent )
        {
            for ( I32 i = 0; i < indent; ++i )
            {
                target.append( "    " );
            }
            target.append( text );
        };

        switch ( type )
        {
            case CommandType::BEGIN_RENDER_PASS:
            case CommandType::BEGIN_DEBUG_SCOPE:
            {
                append( out, GFX::ToString( cmd, type, to_U16( crtIndent ) ), crtIndent );
                ++crtIndent;
            }break;
            case CommandType::END_RENDER_PASS:
            case CommandType::END_DEBUG_SCOPE:
            {
                --crtIndent;
                append( out, GFX::ToString( cmd, type, to_U16( crtIndent ) ), crtIndent );
            }break;
            default:
            {
                append( out, GFX::ToString( cmd, type, to_U16( crtIndent ) ), crtIndent );
            }break;
        }
    }

    string CommandBuffer::toString() const
    {
        I32 crtIndent = 0;
        string out = "\n\n\n\n";
        size_t idx = 0u;
        for ( CommandBase* cmd : _commands )
        {
            out.append( "[ " + std::to_string( idx++ ) + " ]: " );
            ToString( *cmd, cmd->type(), crtIndent, out );
            out.append( "\n" );
        }
        out.append( "\n\n\n\n" );

        return out;
    }

    namespace
    {
        [[nodiscard]] bool SamePushData( const SendPushConstantsCommand& lhs,
                                         const SendPushConstantsCommand& rhs ) noexcept
        {
            if ( lhs._fastData.dataFlags() != rhs._fastData.dataFlags() ||
                 std::memcmp( lhs._fastData.data, rhs._fastData.data, PushConstantsStruct::MaxSize() ) != 0 )
            {
                return false;
            }
            if ( lhs._uniformData == rhs._uniformData )
            {
                return true;
            }
            if ( lhs._uniformData == nullptr || rhs._uniformData == nullptr )
            {
                return false;
            }

            const auto& lhsEntries = lhs._uniformData->entries();
            const auto& rhsEntries = rhs._uniformData->entries();
            if ( lhsEntries.size() != rhsEntries.size() )
            {
                return false;
            }
            for ( size_t i = 0u; i < lhsEntries.size(); ++i )
            {
                const UniformData::Entry& a = lhsEntries[i];
                const UniformData::Entry& b = rhsEntries[i];
                if ( a._bindingHash != b._bindingHash || a._type != b._type ||
                     a._range._length != b._range._length )
                {
                    return false;
                }
                if ( a._range._length > 0u &&
                     std::memcmp( lhs._uniformData->data( a._range._startOffset ),
                                  rhs._uniformData->data( b._range._startOffset ), a._range._length ) != 0 )
                {
                    return false;
                }
            }
            return true;
        }

        [[nodiscard]] bool CanBatchIndirectDraw( const GenericDrawCommand& draw ) noexcept
        {
            return ClassifyIndirectDraw( draw ) == IndirectDrawCandidate::CANDIDATE;
        }
    }

    IndirectDrawCandidate ClassifyIndirectDraw( const GenericDrawCommand& draw ) noexcept
    {
        constexpr U16 requiredOptions = to_base( CmdRenderOptions::RENDER_GEOMETRY |
                                                 CmdRenderOptions::RENDER_INDIRECT );
        if ( draw._renderOptions != requiredOptions )
        {
            return IndirectDrawCandidate::OPTIONS;
        }
        if ( draw._cmd.indexCount == 0u )
        {
            return IndirectDrawCandidate::NO_INDICES;
        }
        if ( draw._sourceBuffersCount != 2u || draw._sourceBuffers == nullptr )
        {
            return IndirectDrawCandidate::BUFFERS;
        }
        if ( draw._drawCount != 1u )
        {
            return IndirectDrawCandidate::MULTI_RECORD;
        }
        if ( draw._cmd.instanceCount != 1u )
        {
            return IndirectDrawCandidate::INSTANCED;
        }
        return IndirectDrawCandidate::CANDIDATE;
    }

    size_t CollectIndirectDrawBatch( const CommandBuffer::CommandList& commands,
                                     const size_t drawIndex,
                                     const bool shaderCompatible,
                                     const U32 maxDrawCount,
                                     GenericDrawCommand& batchOut,
                                     IndirectBatchStop* stopOut ) noexcept
    {
        IndirectBatchStop stop = IndirectBatchStop::NOT_STARTED;
        size_t consumed = 0u;

        if ( shaderCompatible && maxDrawCount > 2u && drawIndex > 0u &&
             drawIndex < commands.size() && commands[drawIndex] != nullptr &&
             commands[drawIndex - 1u] != nullptr &&
             commands[drawIndex]->type() == CommandType::DRAW_COMMANDS &&
             commands[drawIndex - 1u]->type() == CommandType::SEND_PUSH_CONSTANTS )
        {
            const DrawCommand* firstDraw = commands[drawIndex]->As<DrawCommand>();
            if ( firstDraw->_drawCommands.size() == 1u && CanBatchIndirectDraw( firstDraw->_drawCommands.front() ) )
            {
                const SendPushConstantsCommand* firstPush = commands[drawIndex - 1u]->As<SendPushConstantsCommand>();
                GenericDrawCommand batch = firstDraw->_drawCommands.front();
                while ( true )
                {
                    if ( commands.size() - drawIndex - consumed <= 2u )
                    {
                        stop = IndirectBatchStop::END_OF_BUFFER;
                        break;
                    }
                    if ( batch._drawCount >= maxDrawCount - 1u )
                    {
                        stop = IndirectBatchStop::DRAW_LIMIT;
                        break;
                    }

                    const CommandBase* pushBase = commands[drawIndex + consumed + 1u];
                    const CommandBase* drawBase = commands[drawIndex + consumed + 2u];
                    if ( pushBase == nullptr || drawBase == nullptr ||
                         pushBase->type() != CommandType::SEND_PUSH_CONSTANTS ||
                         drawBase->type() != CommandType::DRAW_COMMANDS )
                    {
                        stop = IndirectBatchStop::NEXT_COMMANDS;
                        break;
                    }

                    const auto* push = static_cast<const SendPushConstantsCommand*>( pushBase );
                    const auto* draw = static_cast<const DrawCommand*>( drawBase );
                    if ( draw->_drawCommands.size() != 1u || !CanBatchIndirectDraw( draw->_drawCommands.front() ) )
                    {
                        stop = IndirectBatchStop::NEXT_DRAW;
                        break;
                    }

                    const GenericDrawCommand& next = draw->_drawCommands.front();
                    if ( !Compatible( batch, next ) )
                    {
                        stop = IndirectBatchStop::BUFFERS;
                        break;
                    }
                    if ( next._commandOffset <= batch._commandOffset ||
                         next._commandOffset - batch._commandOffset != batch._drawCount )
                    {
                        stop = IndirectBatchStop::OFFSET_GAP;
                        break;
                    }
                    if ( !SamePushData( *firstPush, *push ) )
                    {
                        stop = IndirectBatchStop::PUSH_DATA;
                        break;
                    }

                    ++batch._drawCount;
                    consumed += 2u;
                }

                if ( consumed > 0u )
                {
                    batchOut = batch;
                }
            }
        }

        if ( stopOut != nullptr )
        {
            *stopOut = stop;
        }
        return consumed;
    }

    bool BatchDrawCommands( GenericDrawCommand& previousGDC, GenericDrawCommand& currentGDC ) noexcept
    {
        // Instancing is not compatible with MDI. Well, it might be, but I can't be bothered a.t.m. to implement it -Ionut
        if ( previousGDC._cmd.instanceCount != currentGDC._cmd.instanceCount && (previousGDC._cmd.instanceCount > 1 || currentGDC._cmd.instanceCount > 1) )
        {
            return false;
        }

        // Batch-able commands must share the same buffer and other various state
        if ( !Compatible( previousGDC, currentGDC ) )
        {
            return false;
        }
        const U32 offsetCrt = to_U32( currentGDC._commandOffset );
        const U32 offsetPrev = to_U32( previousGDC._commandOffset );
        if ( offsetCrt - offsetPrev == previousGDC._drawCount )
        {
            // If the rendering commands are batch-able, increase the draw count for the previous one
            previousGDC._drawCount += currentGDC._drawCount;
            // And set the current command's draw count to zero so it gets removed from the list later on
            currentGDC._drawCount = 0;
            return true;
        }

        return false;
    }

    bool Merge( DrawCommand* prevCommand, DrawCommand* crtCommand )
    {
        PROFILE_SCOPE_AUTO( Profiler::Category::Graphics );

        auto& commands = prevCommand->_drawCommands;
        commands.insert( cend( commands ),
                            eastl::make_move_iterator( begin( crtCommand->_drawCommands ) ),
                            eastl::make_move_iterator( end( crtCommand->_drawCommands ) ) );
        crtCommand->_drawCommands.clear();

        return true;
    }

    bool Merge( GFX::MemoryBarrierCommand* lhs, GFX::MemoryBarrierCommand* rhs )
    {
        for ( const BufferLock& otherLock : rhs->_bufferLocks )
        {
            bool found = false;
            for ( BufferLock& ourLock : lhs->_bufferLocks )
            {
                if ( ourLock._buffer && 
                     otherLock._buffer &&
                     ourLock._buffer->getGUID() == otherLock._buffer->getGUID() )
                {
                    found = true;
                }

                if ( found)
                {
                    if ( ourLock._type == otherLock._type )
                    {
                        Merge( ourLock._range, otherLock._range );
                        break;
                    }
                    else
                    {
                        found = false;
                    }
                }
            }
            if ( !found )
            {
                lhs->_bufferLocks.push_back( otherLock );
            }
        }

        for ( const TextureLayoutChange& otherChange : rhs->_textureLayoutChanges )
        {
            bool found = false;
            for ( TextureLayoutChange& ourChange : lhs->_textureLayoutChanges )
            {
                if ( ourChange._targetView == otherChange._targetView)
                {
                    found = true;
                    ourChange._targetLayout = otherChange._targetLayout;
                    break;
                }
            }
            if ( !found )
            {
                lhs->_textureLayoutChanges.push_back(otherChange);
            }
        }

        return true;
    }

    bool Merge(SendPushConstantsCommand* lhs, SendPushConstantsCommand* rhs)
    {
        using Flags = PushConstantsStruct::DataFlags;
        PushConstantsStruct mergedFast = lhs->_fastData;
        {
            const Flags lFlags = lhs->_fastData.dataFlags();
            const Flags rFlags = rhs->_fastData.dataFlags();

            if (rFlags != Flags::NONE)
            {
                if (lFlags == Flags::NONE)
                {
                    mergedFast = rhs->_fastData;
                }
                else
                {
                    const bool rFirst  = (rFlags & Flags::FIRST) != 0;
                    const bool rSecond = (rFlags & Flags::SECOND) != 0;
                    const bool lFirst  = (lFlags & Flags::FIRST) != 0;
                    const bool lSecond = (lFlags & Flags::SECOND) != 0;

                    if ((rFirst && lFirst && lhs->_fastData.data[0] != rhs->_fastData.data[0]) ||
                        (rSecond && lSecond && lhs->_fastData.data[1] != rhs->_fastData.data[1]))
                    {
                        return false;
                    }

                    if (rFirst)
                    {
                        mergedFast.data[0] = rhs->_fastData.data[0];
                    }

                    if (rSecond)
                    {
                        mergedFast.data[1] = rhs->_fastData.data[1];
                    }
                    mergedFast.computeFlags();
                }
            }
        }

        UniformData* lhsUniforms = lhs->_uniformData;
        UniformData* rhsUniforms = rhs->_uniformData;

        if (lhsUniforms != nullptr && rhsUniforms != nullptr)
        {
            if (!Merge(*lhsUniforms, *rhsUniforms))
            {
                return false;
            }
        }

        lhs->_fastData = mergedFast;
        if (lhsUniforms == nullptr)
        {
            lhs->_uniformData = rhsUniforms;
        }

        return true;
    }

}; //namespace Divide::GFX
