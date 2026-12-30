

#include "Headers/SelectionSystem.h"

#include "Graphs/Headers/SceneGraphNode.h"

namespace Divide
{

    SelectionSystem::SelectionSystem( ECS::ECSEngine& parentEngine, PlatformContext& context )
        : PlatformContextComponent( context )
        , ECSSystem( parentEngine )
    {
    }

    SelectionSystem::~SelectionSystem()
    {
    }

    bool SelectionSystem::saveCache( const SceneGraphNode* sgn, ByteBuffer& outputBuffer )
    {
        if ( Parent::saveCache( sgn, outputBuffer ) )
        {
            const SelectionComponent* sComp = sgn->GetComponent<SelectionComponent>();
            if ( sComp != nullptr && !sComp->saveCache( outputBuffer ) )
            {
                return false;
            }

            return true;
        }

        return false;
    }

    bool SelectionSystem::loadCache( SceneGraphNode* sgn, ByteBuffer& inputBuffer )
    {
        if ( Parent::loadCache( sgn, inputBuffer ) )
        {
            SelectionComponent* sComp = sgn->GetComponent<SelectionComponent>();
            if ( sComp != nullptr && !sComp->loadCache( inputBuffer ) )
            {
                return false;
            }

            return true;
        }

        return false;
    }
} //namespace Divide
