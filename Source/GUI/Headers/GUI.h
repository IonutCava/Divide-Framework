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
#ifndef GUI_H_
#define GUI_H_

#include "GUIInterface.h"
#include "Core/Headers/FrameListener.h"
#include "Core/Headers/KernelComponent.h"
#include "GUI/CEGUIAddons/Headers/CEGUIInput.h"
#include "Platform/Video/Headers/PushConstants.h"
#include "Platform/Video/Textures/Headers/Texture.h"
#include "Platform/Input/Headers/InputAggregatorInterface.h"
namespace CEGUI
{
    class CEGUIRenderer;
    class DVDTextureTarget;
};

struct FONScontext;

namespace Divide
{

namespace GFX
{
    class CommandBuffer;
    struct MemoryBarrierCommand;
};

class Scene;
class Pipeline;
class GUIConsole;
class GUIElement;
class ShaderProgram;
class ResourceCache;
class SceneGraphNode;
class PlatformContext;
class SceneGUIElements;

struct ImageView;
struct TextElementBatch;
struct SizeChangeParams;

FWD_DECLARE_MANAGED_STRUCT( DVDFONSContext );

class GUI final : public GUIInterface,
                  public KernelComponent,
                  public FrameListener,
                  public Input::InputAggregatorInterface
{
    public:
        using GUIMapPerScene = hashMap<I64, SceneGUIElements*>;

    public:
        explicit GUI( Kernel& parent );
        ~GUI() override;

        [[nodiscard]] ErrorCode init( PlatformContext& context );
        void destroy();

        /// Render all elements that need their own internal render targets (e.g. CEGUI). Call once per frame, before drawWindowOverlay().
        void preDraw( GFX::CommandBuffer& bufferInOut, GFX::MemoryBarrierCommand& memCmdInOut );
        /// Go through all of the registered scene gui elements and gather all of the render commands. Call for every view.
        void draw( const Rect<I32>& viewport, GFX::CommandBuffer& bufferInOut, GFX::MemoryBarrierCommand& memCmdInOut );
        /// Lays CEGUI over the whole window, at one CEGUI unit per pixel of the rendering resolution. Call once per frame, after
        /// the last view. Interfaces for one view belong in a child window that covers it.
        void drawWindowOverlay( GFXDevice& context, const Rect<I32>& windowViewport, GFX::CommandBuffer& bufferInOut );
        /// Text rendering is handled exclusively by Mikko Mononen's FontStash library (https://github.com/memononen/fontstash)
        void drawText( const TextElementBatch& batch, const Rect<I32>& targetViewport, GFX::CommandBuffer& bufferInOut, GFX::MemoryBarrierCommand& memCmdInOut, bool pushCamera = true);
        /// Mostly used by CEGUI to keep track of screen dimensions
        void onResolutionChange( const SizeChangeParams& params );
        /// When we change a scene, we want to toggle our current scene GUI elements off and toggle the new scene's elements on
        void onChangeScene( Scene* newScene );
        /// When we unload a scene, we unload all of its GUI elements. ToDo: Scene should own these and scene should submit to GUI for rendering. Current logic is backwards -Ionut
        void onUnloadScene( Scene* scene );
        /// Main update call. Used to tick gui elements (cursors, animations, etc)
        void update( U64 deltaTimeUS );
        template <typename T> requires std::is_base_of_v<GUIElement, T>
        [[nodiscard]] T* getSceneGUIElementImpl( const I64 sceneID, const U64 elementName ) { return static_cast<T*>(getSceneGUIElementImpl( sceneID, elementName, T::Type )); }
        template <typename T> requires std::is_base_of_v<GUIElement, T>
        [[nodiscard]] T* getSceneGUIElementImpl( const I64 sceneID, const I64 elementID ) { return static_cast<T*>(getSceneGUIElementImpl( sceneID, elementID, T::Type )); }
        [[nodiscard]] GUIConsole& getConsole() noexcept { return *_console; }
        [[nodiscard]] const GUIConsole& getConsole() const noexcept { return *_console; }
        /// Get a pointer to the root sheet that CEGUI renders into
        [[nodiscard]] CEGUI::Window* rootSheet() const noexcept { return _rootSheet; }
        [[nodiscard]] GUIMessageBox* getDefaultMessageBox() const noexcept { return _defaultMsgBox.get(); }
        void setCursorPosition( I32 x, I32 y );
        [[nodiscard]] bool isEditBoxFocused() const;
        void releaseEditBoxFocus();
        /// Provides direct access to the CEGUI context. Used by plugins  (e.g. GUIConsole, GUIInput, etc)
        [[nodiscard]] CEGUI::GUIContext* getCEGUIContext() noexcept;
        void showDebugCursor( bool state );
        /// Debug cursor state. The debug cursor is a the cursor as it's know internally to CEGUI (based on its internal position and state)
        PROPERTY_R( bool, showDebugCursor, false );
        /// The "skin" used by CEGUI
        PROPERTY_R( string, defaultGUIScheme, "GWEN" );
        /// We should avoid rendering text as fast as possible
        PROPERTY_RW( U64, textRenderInterval, Time::MillisecondsToMicroseconds( 10 ) );


    protected:
         bool frameStarted( const FrameEvent& evt ) override;

         [[nodiscard]] bool onKeyInternal(Input::KeyEvent& argInOut) override;
         [[nodiscard]] bool onMouseMovedInternal(Input::MouseMoveEvent& argInOut) override;
         [[nodiscard]] bool onMouseButtonInternal(Input::MouseButtonEvent& argInOut) override;
         void onLockedOutMouseButton(Input::MouseButtonEvent& argInOut) override;
         [[nodiscard]] bool onLockedOutKey(Input::KeyEvent& argInOut) override;
         [[nodiscard]] bool onJoystickButtonInternal(Input::JoystickEvent& argInOut) override;
         [[nodiscard]] bool onJoystickAxisMovedInternal(Input::JoystickEvent& argInOut) override;
         [[nodiscard]] bool onJoystickPovMovedInternal(Input::JoystickEvent& argInOut) override;
         [[nodiscard]] bool onJoystickBallMovedInternal(Input::JoystickEvent& argInOut) override;
         [[nodiscard]] bool onJoystickRemapInternal(Input::JoystickEvent& argInOut) override;
         [[nodiscard]] bool onTextInputInternal(Input::TextInputEvent& argInOut) override;
         [[nodiscard]] bool onTextEditInternal(Input::TextEditEvent& argInOut) override;
         [[nodiscard]] bool onDeviceAddOrRemoveInternal(Input::InputEvent& argInOut) override;

    private:
        //// Try to find the requested FontStash font in the font cache. Load on cache miss.
        [[nodiscard]] I32 getFont( const Str<64>& fontName );
        [[nodiscard]] GUIElement* getSceneGUIElementImpl( I64 sceneID, U64 elementName, GUIType type ) const;
        [[nodiscard]] GUIElement* getSceneGUIElementImpl( I64 sceneID, I64 elementID, GUIType type ) const;
        /// Used to recreate and re-register the default message box if needed (usually on scene change)
        void recreateDefaultMessageBox();

    protected:
        friend class SceneGUIElements;
        /// The root window into which CEGUI anchors all of its elements
        CEGUI::Window* _rootSheet{nullptr};
        CEGUI::GUIContext* _ceguiContext{nullptr};

    private:
        bool _init{false};
        /// Used to implement key repeat
        CEGUIInput _ceguiInput;  
        /// Renders CEGUI through the Divide GFX interface.
        CEGUI::CEGUIRenderer* _ceguiRenderer{ nullptr };
        /// Used to render CEGUI elements into. We blit this on top of our scene target.
        CEGUI::DVDTextureTarget* _renderTextureTarget{nullptr};
        /// Our custom in-game console (for logs and commands. A la Quake's ~-console)
        std::unique_ptr<GUIConsole> _console;
        std::unique_ptr<GUIMessageBox> _defaultMsgBox;
        /// Each scene has its own gui elements! (0 = global). We keep a pointer to the scene but we really shouldn't. Scene should feed itself into GUI.
        Scene* _activeScene{nullptr};
        /// All the GUI elements created per scene
        GUIMapPerScene _guiStack{};
        /// Guards _guiStack
        mutable SharedMutex _guiStackLock{};
        /// We use Font Stash (https://github.com/memononen/fontstash) for rendering basic text on the screen. This is our own Divide::GFX based context object used for rendering.
        DVDFONSContext_uptr _fonsContext;
        /// A cache of all font IDs used by Font Stash stored by name ID
        hashMap<U64, I32> _fonts;
        /// A cache of the last requested font by name to avoid a lookup in the fonts map
        hashAlg::pair<Str<64>, I32> _fontCache = { "", -1 };
        Pipeline* _textRenderPipeline{nullptr};
        Handle<ShaderProgram> _textRenderShader = INVALID_HANDLE<ShaderProgram>;
        Handle<ShaderProgram> _ceguiRenderShader = INVALID_HANDLE<ShaderProgram>;
        /// The rendering resolution CEGUI is laid out for; zero until the first resolution change
        vec2<U16> _ceguiResolution{};
    };

};  // namespace Divide
#endif
