// Copyright (c) 2026 DIVIDE-Studio

#pragma once
#ifndef DVD_NODE_DRAW_COMMANDS_H_
#define DVD_NODE_DRAW_COMMANDS_H_

#include "GenericDrawCommand.h"

#include "Platform/Threading/Headers/SharedMutex.h"

namespace Divide
{

/// The draw commands of one node. They are built once and never change afterwards, so every pass can read them without a lock.
/// The render options can still change. Only copies of the commands carry them.
class NodeDrawCommands
{
  public:
    /// Empty until the commands are built
    [[nodiscard]] std::span<const GenericDrawCommand> commands() const noexcept
    {
        return _isBuilt.load( std::memory_order_acquire ) ? std::span<const GenericDrawCommand>{ _commands.data(), _commands.size() }
                                                          : std::span<const GenericDrawCommand>{};
    }

    /// Calls build( commands ) unless an earlier call has already added commands. Returns whether there are any commands now.
    /// Thread safe: a call that arrives during a build waits for its result.
    template<typename Func>
    [[nodiscard]] bool buildOnce( Func&& build );

    void setRenderOptions( bool geometry, bool wireframe ) noexcept;

    /// Replaces the contents of commandsOut with the commands and the current render options
    void copyTo( GenericDrawCommandContainer& commandsOut ) const;

  private:
    GenericDrawCommandContainer _commands;
    Mutex                       _buildLock;
    std::atomic<bool>           _renderGeometry{ true };
    std::atomic<bool>           _renderWireframe{ false };
    std::atomic<bool>           _isBuilt{ false };
};

} //namespace Divide

#include "NodeDrawCommands.inl"

#endif //DVD_NODE_DRAW_COMMANDS_H_
