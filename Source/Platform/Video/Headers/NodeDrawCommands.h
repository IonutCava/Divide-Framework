// Copyright (c) 2026 DIVIDE-Studio

#pragma once
#ifndef DVD_NODE_DRAW_COMMANDS_H_
#define DVD_NODE_DRAW_COMMANDS_H_

#include "GenericDrawCommand.h"

#include "Platform/Threading/Headers/SharedMutex.h"

namespace Divide
{

/// The draw commands of one node. Passes read them without a lock, so reset them only between frames.
class NodeDrawCommands
{
  public:
    [[nodiscard]] std::span<const GenericDrawCommand> commands() const noexcept
    {
        return _isBuilt.load( std::memory_order_acquire ) ? std::span<const GenericDrawCommand>{ _commands.data(), _commands.size() }
                                                          : std::span<const GenericDrawCommand>{};
    }

    /// Calls build( commands ) unless there are commands already. Returns whether there are any now.
    template<typename Func>
    [[nodiscard]] bool buildOnce( Func&& build );

    void reset() noexcept;

    void setRenderOptions( bool geometry, bool wireframe ) noexcept;

    /// Only these copies carry the render options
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
