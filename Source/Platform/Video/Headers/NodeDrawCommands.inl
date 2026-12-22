// Copyright (c) 2026 DIVIDE-Studio

#pragma once
#ifndef DVD_NODE_DRAW_COMMANDS_INL_
#define DVD_NODE_DRAW_COMMANDS_INL_

namespace Divide
{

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

} //namespace Divide

#endif //DVD_NODE_DRAW_COMMANDS_INL_
