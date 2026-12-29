// Copyright (c) 2026 DIVIDE-Studio

#include "Headers/ModelSpawnQueue.h"

namespace Divide
{
    void ModelSpawnQueue::push( ModelSpawnRequest request )
    {
        _unresolved.push_back( Entry{ ._request = MOV( request ) } );
    }

    void ModelSpawnQueue::cancel()
    {
        for ( Entry& entry : _unresolved )
        {
            entry._cancelled = true;
        }
        for ( ModelSpawnRequest& request : _ready )
        {
            _unresolved.push_back( Entry{ ._request = MOV( request ), ._cancelled = true } );
        }
        _ready.clear();
    }

    bool ModelSpawnQueue::loading( const std::string_view assetName ) const noexcept
    {
        return std::ranges::any_of( _unresolved, [assetName]( const Entry& entry )
        {
            return !entry._cancelled && assetName == entry._request._assetName.c_str();
        } );
    }

    bool ModelSpawnQueue::empty() const noexcept
    {
        return _unresolved.empty() && _ready.empty();
    }

    ModelSpawnRequest* ModelSpawnQueue::front() noexcept
    {
        return _ready.empty() ? nullptr : &_ready.front();
    }

    ModelSpawnRequest ModelSpawnQueue::takeFront()
    {
        DIVIDE_ASSERT( !_ready.empty() );
        ModelSpawnRequest request = MOV( _ready.front() );
        _ready.erase( _ready.begin() );
        return request;
    }
} //namespace Divide
