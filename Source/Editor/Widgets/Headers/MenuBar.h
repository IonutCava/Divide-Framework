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
#ifndef DVD_EDITOR_MENU_BAR_H_
#define DVD_EDITOR_MENU_BAR_H_

#include "Core/Headers/PlatformContextComponent.h"
#include "Geometry/Shapes/Headers/Object3D.h"

#include <ImGuiMisc/imguifilesystem/imguifilesystem.h>

namespace Divide
{
    struct SceneEntry;

    class Texture;

    class MenuBar final : public PlatformContextComponent, NonMovable {
        enum class DebugObject : U8 {
            SPONZA = 0,
            COUNT
        };

    public:
        enum class Command : U8 {
            NONE = 0,
            NEW_SCENE,
            SAVE_SCENE,
            SAVE_SCENE_AS
        };

        explicit MenuBar(PlatformContext& context, bool mainMenu);
        ~MenuBar();
        void draw(bool readOnly, bool optionsOpen);
        void updateTitleDragArea() const;
        [[nodiscard]] static ImVec4 FrameTimingColour( F32 elapsedMS, I16 frameRateLimit );

        /// Runs with the next draw, for keyboard shortcuts
        PROPERTY_RW( Command, queuedCommand, Command::NONE );

    protected:
        void drawFileMenu(bool modifierPressed);
        void drawEditMenu(bool modifierPressed) const;
        void drawProjectMenu(bool modifierPressed) const;
        void drawObjectMenu(bool modifierPressed);
        void drawToolsMenu(bool modifierPressed);
        void drawWindowsMenu(bool modifierPressed) const;
        void drawPostFXMenu(bool modifierPressed) const;
        void drawDebugMenu(bool modifierPressed);
        void drawHelpMenu(bool modifierPressed);
        void drawTitleBand();
        void drawTitleBandControls( bool readOnly, bool optionsOpen );
        F32 drawThemeSelector( F32 leftLimit, F32 rightLimit, bool hasWindowControls ) const;
        /// Draws the UI scale label, preset dropdown, and divider before rightLimit. Returns their left edge, or rightLimit if they don't fit.
        F32 drawUIScaleControl( F32 leftLimit, F32 rightLimit ) const;
        F32 drawDiagnosticsControl( F32 leftLimit, F32 rightLimit ) const;
        void drawAboutDialog();
        void spawnDebugObject(DebugObject object, bool modifierPressed) const;

        void run( Command command );
        void saveAndDrawModalPopup( const SceneEntry& targetScene );

    protected:
        bool _isMainMenu = true;
        bool _quitPopup = false;
        bool _restartPopup = false;
        bool _newScenePopup = false;
        bool _saveSceneAsPopup = false;
        bool _closePopup = false;
        bool _savePopup = false;
        bool _aboutPopup = false;
        SceneNodeType _newPrimitiveType = SceneNodeType::COUNT;
        DebugObject _debugObject = DebugObject::COUNT;
        
        string _errorMsg = "";
        vector<Handle<Texture>> _previewTextures;
        Handle<Texture> _logoIcon = INVALID_HANDLE<Texture>;
        F32 _menuBarClipBottom = 0.f;
        Rect<I32> _titleDragArea{};
        
        ImGuiFs::Dialog _sceneOpenDialog;
        ImGuiFs::Dialog _sceneSaveDialog;
    };

    FWD_DECLARE_MANAGED_CLASS(MenuBar);
} //namespace Divide

#endif //DVD_EDITOR_MENU_BAR_H_
