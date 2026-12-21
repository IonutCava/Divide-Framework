/*
   Copyright (c) 2018 DIVIDE-Studio
   Copyright (c) 2009 Ionut Cava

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
#ifndef DVD_INPUT_EVENT_HANDLER_H_
#define DVD_INPUT_EVENT_HANDLER_H_

#include "Platform/Headers/SDLEventListener.h"
#include "GamepadSlots.h"

struct SDL_Gamepad;

namespace Divide {

class Kernel;
class Application;

namespace Input {

struct InputAggregatorInterface;
class InputHandler final : public SDLEventListener
{
   public:
    explicit InputHandler(InputAggregatorInterface& eventListener, Application& app) noexcept;
    ~InputHandler() override;

    /// The open gamepads, by binding slot.
    [[nodiscard]] const GamepadSlots& gamepads() const noexcept { return _gamepadSlots; }

  protected:
    bool onSDLEvent(SDL_Event event) override;

  private:
    /// Returns false if the pad cannot be used: SDL failed to open it or every slot is taken.
    [[nodiscard]] bool openGamepad(U32 deviceID);
    void closeGamepad(U32 deviceID);
    /// SDL also reports an open gamepad as a joystick; its joystick events would duplicate the gamepad's.
    [[nodiscard]] bool isGamepad(U32 deviceID) const noexcept;

  protected:
    std::array<SDL_Gamepad*, GamepadSlots::CAPACITY> _gamepads{};
    GamepadSlots _gamepadSlots;
    Application& _app;
    InputAggregatorInterface& _eventListener;
    bool _gamepadSubsystem{ false };
};

};  // namespace Input
};  // namespace Divide;

#endif //DVD_INPUT_EVENT_HANDLER_H_
