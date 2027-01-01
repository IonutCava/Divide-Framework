

#include "Headers/DefaultScene.h"

#include "GUI/Headers/GUIButton.h"

#include "Core/Headers/PlatformContext.h"
#include "Managers/Headers/ProjectManager.h"
#include "Rendering/PostFX/Headers/PostFX.h"
#include "Rendering/Camera/Headers/Camera.h"

#include "Dynamics/Entities/Units/Headers/Player.h"

#include "ECS/Components/Headers/RenderingComponent.h"
#include "ECS/Components/Headers/DirectionalLightComponent.h"

#include "Core/Headers/Kernel.h"
#include "Core/Headers/Application.h"
#include "GUI/Headers/SceneGUIElements.h"
#include "Platform/Headers/DisplayWindow.h"
#include "Managers/Headers/RenderPassManager.h"
#include "Utility/Headers/Localization.h"


namespace Divide 
{


DefaultScene::DefaultScene(PlatformContext& context, Project& parent, const SceneEntry& entry)
    : Scene(context, parent, entry)
{
    Scene::DEFAULT_SCENE_GUID = getGUID();
}

bool DefaultScene::load() {
    const bool loadState = Scene::load();
    state()->saveLoadDisabled(true);

    addGuiTimer(TimerClass::APP_TIME,
                 Time::SecondsToMicroseconds( 0.25),
                 [this]( [[maybe_unused]] const U64 elapsedTimeUS )
                 {
                     static Str<128> line;
                     Util::StringFormatTo( line, LOCALE_TEXT( "SCENE_HUD_RENDER_BIN_COUNT_UPDATED" ), _context.kernel().renderPassManager()->getLastTotalBinSize( RenderStage::DISPLAY ) );
                     _GUI->modifyText( "RenderBinCount", line.c_str(), false );
                 });

    addGuiTimer( TimerClass::APP_TIME,
                 Time::SecondsToMicroseconds( 1.0 ),
                 [this]( const U64 elapsedTimeUS )
                 {
                     static Str<64> line;
                     Util::StringFormatTo( line, LOCALE_TEXT( "SCENE_HUD_ELAPSED_TIME" ), Time::MicrosecondsToSeconds(elapsedTimeUS) );
                     _GUI->modifyText( "timeDisplay", line.c_str(), false );
                 });

    return loadState;
}

void DefaultScene::postLoadMainThread()
{
    _GUI->addText( "timeDisplay",
                   pixelPosition( 60, 80 ),
                   Font::DIVIDE_DEFAULT,
                   UColour4( 64, 64, 355, 255 ),
                   LOCALE_TEXT( "SCENE_HUD_ELAPSED_TIME_INIT" ) );

    _GUI->addText( "RenderBinCount",
                   pixelPosition( 60, 135 ),
                   Font::BATANG,
                   UColour4( 164, 32, 32, 255 ),
                   Util::StringFormat( LOCALE_TEXT( "SCENE_HUD_RENDER_BIN_COUNT" ), 0 ) );
    Scene::postLoadMainThread();
}

}
