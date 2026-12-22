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
#ifndef DVD_CEGUI_INPUT_H_
#define DVD_CEGUI_INPUT_H_

#include "Core/Headers/KeyRouting.h"
#include "Platform/Input/Headers/AutoKeyRepeat.h"
#include "Platform/Input/Headers/InputAggregatorInterface.h"

namespace CEGUI
{
    class Window;
}

namespace Divide {

class GUI;
struct Configuration;

/// This class defines AutoRepeatKey::repeatKey(...) as CEGUI key inputs
class CEGUIInput final : public Input::InputAggregatorInterface,
                         public Input::AutoRepeatKey
{
   public:
    explicit CEGUIInput(GUI& parent) noexcept;
    void init(const Configuration& config) noexcept;
    /// True while typed characters would go to a visible edit box that accepts them
    [[nodiscard]] bool isEditBoxFocused() const;
    void releaseEditBoxFocus();

    [[nodiscard]] bool onKeyInternal(Input::KeyEvent& argInOut) override;
    [[nodiscard]] bool onLockedOutKey(Input::KeyEvent& argInOut) override;
    [[nodiscard]] bool onMouseMovedInternal(Input::MouseMoveEvent& argInOut) override;
    [[nodiscard]] bool onMouseButtonInternal(Input::MouseButtonEvent& argInOut) override;
    [[nodiscard]] bool onJoystickButtonInternal(Input::JoystickEvent& argInOut) override;
    [[nodiscard]] bool onJoystickAxisMovedInternal(Input::JoystickEvent& argInOut) override;
    [[nodiscard]] bool onJoystickPovMovedInternal(Input::JoystickEvent& argInOut) override;
    [[nodiscard]] bool onJoystickBallMovedInternal(Input::JoystickEvent& argInOut) override;
    [[nodiscard]] bool onJoystickRemapInternal(Input::JoystickEvent& argInOut) override;
    [[nodiscard]] bool onTextInputInternal(Input::TextInputEvent& argInOut) override;
    [[nodiscard]] bool onTextEditInternal(Input::TextEditEvent& argInOut) override;
    [[nodiscard]] bool onDeviceAddOrRemoveInternal(Input::InputEvent& argInOut) override;

   protected:
    GUI& _parent;
    KeyRouting _keyRouting{};
    bool _enabled{ false };
    /// The last key pressed is not for the edit box, and neither is the character it types
    bool _ignoreText{ false };
    /// The visible edit box that typed characters would go to, or nullptr
    [[nodiscard]] CEGUI::Window* focusedEditBox() const;
    /// Called on key events: return true if the input was consumed
    bool injectKey(bool pressed, const Input::KeyEvent& evt);
    void repeatKey(const Input::KeyEvent& evt) override;
};

};  // namespace Divide

#endif //DVD_CEGUI_INPUT_H_
