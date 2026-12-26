// Copyright (c) 2026 DIVIDE-Studio

#include "Headers/NodeDrawCommands.h"

namespace Divide
{
    void NodeDrawCommands::reset() noexcept
    {
        LockGuard<Mutex> lock( _buildLock );
        _isBuilt.store( false, std::memory_order_relaxed );
        _commands.clear();
    }

    void NodeDrawCommands::setRenderOptions( const bool geometry, const bool wireframe ) noexcept
    {
        // Rewriting the same value would slow the other passes' reads
        if ( _renderGeometry.load( std::memory_order_relaxed ) != geometry )
        {
            _renderGeometry.store( geometry, std::memory_order_relaxed );
        }
        if ( _renderWireframe.load( std::memory_order_relaxed ) != wireframe )
        {
            _renderWireframe.store( wireframe, std::memory_order_relaxed );
        }
    }

    void NodeDrawCommands::copyTo( GenericDrawCommandContainer& commandsOut ) const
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
} // namespace Divide
