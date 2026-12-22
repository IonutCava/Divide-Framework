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
#ifndef DVD_GUI_CONSOLE_H_
#define DVD_GUI_CONSOLE_H_

constexpr size_t CEGUI_MAX_INPUT_HISTORY = 5;

#include "Core/Headers/PlatformContextComponent.h"
#include "Platform/Input/Headers/Input.h"

namespace CEGUI {
    class FormattedListboxTextItem;
    class EventArgs;
};

namespace Divide {

class GUI;
class ResourceCache;
class PlatformContext;
class GUIConsoleCommandParser;
/// GUIConsole implementation, CEGUI based, as in the practical tutorial series
class GUIConsole final : public PlatformContextComponent {
   public:
    explicit GUIConsole(GUI& parent, PlatformContext& context);
    ~GUIConsole() override;

    void setVisible(bool visible);
    /// Shows or hides the console for the key that asked for it, or KC_UNASSIGNED
    void toggle(Input::KeyCode key);
    /// True for the key that opened the console, while it is open. It closes the console even in the middle of a command.
    [[nodiscard]] bool closesWith(Input::KeyCode key) const;
    bool isVisible() const;

    void update(U64 deltaTimeUS);

    /// Add text to the console Window. Uses a text buffer if the console isn't ready for display yet
    void printText(const Console::OutputEntry& entry);

   protected:
    void RegisterHandlers();
    bool Handle_TextSubmitted(const CEGUI::EventArgs& e);  ///< Handle when we press Enter after typing
    bool Handle_TextInput(const CEGUI::EventArgs& e);  ///< A key is pressed in the console input editbox

   protected:
    friend class GUI;
    void createCEGUIWindow();  ///< The function which will load in the CEGUI Window and register event handlers
    // Post the message to the ChatHistory listbox with a white colour default
    void OutputText(const Console::OutputEntry& text) const;

   protected:
    GUI& _parent;
    bool _init;
    bool _closing;
    Console::EntryType _lastMsgType;
    CEGUI::String _lastMsg;
    CEGUI::Editbox* _editBox;
    CEGUI::Listbox* _outputWindow;
    std::unique_ptr<GUIConsoleCommandParser> _cmdParser;
    CEGUI::Window* _consoleWindow;
    /// The command being typed
    CEGUI::String _inputBuffer;
    std::deque<CEGUI::String> _inputHistory;
    I16 _inputHistoryIndex;
    Input::KeyCode _toggleKey{ Input::KeyCode::KC_UNASSIGNED };
    
    moodycamel::ConcurrentQueue<Console::OutputEntry> _outputBuffer;

    size_t _consoleCallbackIndex;
};

};  // namespace Divide

#endif //DVD_GUI_CONSOLE_H_
