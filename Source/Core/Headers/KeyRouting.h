// Copyright (c) 2026 DIVIDE-Studio

#pragma once
#ifndef DVD_CORE_KEY_ROUTING_H_
#define DVD_CORE_KEY_ROUTING_H_

#include "Platform/Headers/PlatformDataTypes.h"

#include <array>

namespace Divide
{
    /// Gives every held key one owner. The first press decides whether this consumer keeps the key; its repeats and its
    /// release follow, even if focus moved in between. Without that, a key held while focus changes sticks for one side.
    class KeyRouting
    {
    public:
        [[nodiscard]] bool route(const U8 key, const bool pressed, const bool consume) noexcept
        {
            if (pressed)
            {
                if (!_down[key])
                {
                    _down[key] = true;
                    _consumed[key] = consume;
                }
                return _consumed[key];
            }
            const bool result = _down[key] ? _consumed[key] : consume;
            _down[key] = false;
            _consumed[key] = false;
            _forwarded[key] = false;
            return result;
        }

        void markForwarded(const U8 key) noexcept
        {
            _forwarded[key] = true;
        }

        [[nodiscard]] bool consumedPress(const U8 key) const noexcept
        {
            return _down[key] && _consumed[key];
        }

        [[nodiscard]] bool forwardedPress(const U8 key) const noexcept
        {
            return _down[key] && _forwarded[key];
        }

        /// Closing: every held key keeps its owner, but ImGui, whose keys are cleared, no longer holds any
        void suspend() noexcept
        {
            _forwarded = {};
        }

        /// While closed or locked out: swallows the repeats and the release of a press this consumer kept. A new press
        /// is the game's and stays so afterwards, so its release reaches the game whatever has focus.
        [[nodiscard]] bool routeWhileClosed( const U8 key, const bool pressed ) noexcept
        {
            const bool owned = _down[key] && _consumed[key];
            _down[key] = pressed;
            if ( !pressed )
            {
                _consumed[key] = false;
            }
            return owned;
        }

    private:
        std::array<bool, 256> _down{};
        std::array<bool, 256> _consumed{};
        std::array<bool, 256> _forwarded{};
    };
} // namespace Divide

#endif // DVD_CORE_KEY_ROUTING_H_
