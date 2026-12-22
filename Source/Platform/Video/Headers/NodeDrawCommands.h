// Copyright (c) 2026 DIVIDE-Studio

#pragma once
#ifndef DVD_NODE_DRAW_COMMANDS_H_
#define DVD_NODE_DRAW_COMMANDS_H_

#include "GenericDrawCommand.h"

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
        return _built.load( std::memory_order_acquire ) ? std::span<const GenericDrawCommand>{ _commands.data(), _commands.size() }
                                                        : std::span<const GenericDrawCommand>{};
    }

    /// Calls build( commands ) unless an earlier call has already added commands. Returns whether there are any commands now.
    /// Thread safe: a call that arrives during a build waits for its result.
    template<typename Func>
    bool buildOnce( Func&& build );

    void setRenderOptions( bool geometry, bool wireframe ) noexcept;

    /// Replaces the contents of commandsOut with the commands and the current render options
    void copyTo( GenericDrawCommandContainer& commandsOut ) const;

  private:
    GenericDrawCommandContainer _commands;
    Mutex                       _buildLock;
    std::atomic<bool>           _renderGeometry{ true };
    std::atomic<bool>           _renderWireframe{ false };
    std::atomic<bool>           _built{ false };
};

template<typename Func>
bool NodeDrawCommands::buildOnce( Func&& build )
{
    if ( _built.load( std::memory_order_acquire ) ) [[likely]]
    {
        return true;
    }

    LockGuard<Mutex> lock( _buildLock );
    if ( !_built.load( std::memory_order_relaxed ) )
    {
        build( _commands );
        _built.store( !_commands.empty(), std::memory_order_release );
    }

    return _built.load( std::memory_order_relaxed );
}

inline void NodeDrawCommands::setRenderOptions( const bool geometry, const bool wireframe ) noexcept
{
    // Every pass sets the same options. Writing only changes keeps the passes from invalidating each other's caches.
    if ( _renderGeometry.load( std::memory_order_relaxed ) != geometry )
    {
        _renderGeometry.store( geometry, std::memory_order_relaxed );
    }
    if ( _renderWireframe.load( std::memory_order_relaxed ) != wireframe )
    {
        _renderWireframe.store( wireframe, std::memory_order_relaxed );
    }
}

inline void NodeDrawCommands::copyTo( GenericDrawCommandContainer& commandsOut ) const
{
    const std::span<const GenericDrawCommand> source = commands();
    commandsOut.assign( source.data(), source.data() + source.size() );

    const bool geometry  = _renderGeometry.load( std::memory_order_relaxed );
    const bool wireframe = _renderWireframe.load( std::memory_order_relaxed );
    for ( GenericDrawCommand& command : commandsOut )
    {
        setOption( command, CmdRenderOptions::RENDER_GEOMETRY, geometry );
        setOption( command, CmdRenderOptions::RENDER_WIREFRAME, wireframe );
    }
}

} //namespace Divide

#endif //DVD_NODE_DRAW_COMMANDS_H_
