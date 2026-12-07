

#include "Headers/GameScript.h"

#include "Managers/Headers/FrameListenerManager.h"

namespace Divide
{

GameScript::GameScript( const eastl::string_view scriptPathOrCode, FrameListenerManager& parent, const U32 callOrder )
    : Script( scriptPathOrCode )
    , FrameListener( "Script", parent, callOrder )
{
}

bool GameScript::frameStarted( [[maybe_unused]] const FrameEvent& evt )
{
    return true;
}

bool GameScript::framePreRender( [[maybe_unused]] const FrameEvent& evt )
{
    return true;
}

bool GameScript::frameRenderingQueued( [[maybe_unused]] const FrameEvent& evt )
{
    return true;
}

bool GameScript::framePostRender( [[maybe_unused]] const FrameEvent& evt )
{
    return true;
}

bool GameScript::frameEnded( [[maybe_unused]] const FrameEvent& evt )
{
    return true;
}

} //namespace Divide
