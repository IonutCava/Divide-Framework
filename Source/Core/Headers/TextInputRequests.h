// Copyright (c) 2026 DIVIDE-Studio

#pragma once
#ifndef DVD_CORE_TEXT_INPUT_REQUESTS_H_
#define DVD_CORE_TEXT_INPUT_REQUESTS_H_

#include "InputConsumerLock.h"
#include "Platform/Headers/PlatformDataTypes.h"

#include <array>

namespace Divide
{
    /// Text input of a window stays on until the last consumer that asked for it lets go
    class TextInputRequests
    {
    public:
        /// windowID 0 withdraws the request. Call it every frame: that retries a change setTextInput refused.
        template <typename SetTextInput>
        void update( const InputConsumerType consumer, const U32 windowID, SetTextInput&& setTextInput )
        {
            Request& request = _requests[to_base( consumer )];
            if ( request._windowID == windowID )
            {
                return;
            }

            if ( request._windowID != 0u &&
                 !isSharedWindow( consumer, request._windowID ) &&
                 !setTextInput( request._windowID, false, !request._hasFailed ) )
            {
                request._hasFailed = true;
                return;
            }
            request._windowID = 0u;

            if ( windowID != 0u && !setTextInput( windowID, true, !request._hasFailed ) )
            {
                request._hasFailed = true;
                return;
            }
            request._windowID  = windowID;
            request._hasFailed = false;
        }

    private:
        struct Request
        {
            U32  _windowID  = 0u;
            bool _hasFailed = false;
        };

        [[nodiscard]] bool isSharedWindow( const InputConsumerType consumer, const U32 windowID ) const noexcept
        {
            for ( size_t i = 0u; i < _requests.size(); ++i )
            {
                if ( i != to_base( consumer ) && _requests[i]._windowID == windowID )
                {
                    return true;
                }
            }

            return false;
        }

        std::array<Request, to_base( InputConsumerType::COUNT )> _requests{};
    };
} // namespace Divide

#endif // DVD_CORE_TEXT_INPUT_REQUESTS_H_
