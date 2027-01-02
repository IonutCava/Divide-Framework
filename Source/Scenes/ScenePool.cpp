// Copyright (c) 2026 DIVIDE-Studio

#include "Headers/ScenePool.h"

#include "Managers/Headers/ProjectManager.h"
#include "Scripting/Headers/SceneScript.h"
#include "Core/Headers/Console.h"

#include "DefaultScene/Headers/DefaultScene.h"
#include "WarScene/Headers/WarScene.h"
#include "TestNavigation/Headers/TestNavigation.h"
#include "LightEngine/Headers/LightEngine.h"
#include "TestDecals/Headers/TestDecals.h"
#include "TestPlacement/Headers/TestPlacement.h"
#include "Utility/Headers/Localization.h"

namespace Divide {

namespace
{
    class ScriptedScene final : public Scene
    {
    public:
        using Scene::Scene;

    private:
        void postLoadMainThread() override
        {
            Scene::postLoadMainThread();
            _script.emplace( GetSceneFullPath( *this ), _sceneGraph.get() );
        }

        void updateSceneStateInternal( const U64 deltaTimeUS ) override
        {
            if ( _script.has_value() )
            {
                _script->update( deltaTimeUS );
            }
        }

        void onSimulationBegin() override
        {
            if ( !_script.has_value() )
            {
                DIVIDE_UNUSED( restartScript() );
            }
        }

        bool onSimulationReset() override
        {
            DIVIDE_UNUSED( Scene::onSimulationReset() );
            return restartScript();
        }

        bool unload() override
        {
            _script.reset();
            return Scene::unload();
        }

        [[nodiscard]] bool restartScript()
        {
            _script.emplace( GetSceneFullPath( *this ), _sceneGraph.get() );
            if ( !_script->evaluated() )
            {
                Console::errorfn( LOCALE_STR( "ERROR_SCENE_SCRIPT_FAILED_RESTART_SIMULATION_RESET" ) );
                _script.reset();
                return false;
            }
            return true;
        }

        std::optional<SceneScript> _script;
    };
}

namespace SceneList
{
    [[nodiscard]] static SceneFactoryMap& sceneFactoryMap()
    {
        NO_DESTROY static SceneFactoryMap sceneFactory{};
        return sceneFactory;
    }

    [[nodiscard]] static SceneNameMap& sceneNameMap()
    {
        NO_DESTROY static SceneNameMap sceneNameMap{};
        return sceneNameMap;
    }

    void registerSceneFactory(const char* name, const ScenePtrFactory& factoryFunc)
    {
        sceneNameMap()[_ID(name)] = name;
        sceneFactoryMap()[_ID(name)] = factoryFunc;
    }
}

ScenePool::ScenePool(Project& parentMgr)
  : _parentProject(parentMgr)
{
    DIVIDE_ASSERT(!SceneList::sceneFactoryMap().empty());
}

ScenePool::~ScenePool()
{
    vector<std::shared_ptr<Scene>> tempScenes;
    {   
        SharedLock<SharedMutex> r_lock(_sceneLock);
        tempScenes.insert(eastl::cend(tempScenes),
                          eastl::cbegin(_createdScenes),
                          eastl::cend(_createdScenes));
    }

    for (const std::shared_ptr<Scene>& scene : tempScenes)
    {
        Attorney::ProjectScenePool::unloadScene( _parentProject, scene.get());
        deleteScene(scene->getGUID());
    }

    {
        LockGuard<SharedMutex> w_lock(_sceneLock);
        _createdScenes.clear();
    }
}

bool ScenePool::defaultSceneActive() const noexcept
{
    return !_defaultScene || !_activeScene || _activeScene->getGUID() == _defaultScene->getGUID();
}

Scene* ScenePool::activeScene() const noexcept
{
    return _activeScene;
}

void ScenePool::activeScene(Scene& scene) noexcept
{
    _activeScene = &scene;
}

Scene* ScenePool::defaultScene() const noexcept
{
    return _defaultScene;
}

Scene* ScenePool::getOrCreateScene(PlatformContext& context, Project& parent, const SceneEntry& sceneEntry, bool& foundInCache)
{
    DIVIDE_ASSERT(!sceneEntry._name.empty());

    foundInCache = false;
    Scene_ptr ret = nullptr;

    LockGuard<SharedMutex> lock(_sceneLock);
    for (const Scene_ptr& scene : _createdScenes)
    {
        if (scene->resourceName().compare(sceneEntry._name) == 0)
        {
            ret = scene;
            foundInCache = true;
            break;
        }
    }

    if (ret == nullptr)
    {
        const auto creationFunc = SceneList::sceneFactoryMap()[_ID(sceneEntry._name.c_str())];
        if (creationFunc)
        {
            ret = creationFunc(context, parent, sceneEntry );
        }
        // A switch request can come from editor history. Only the current project's discovery grants permission.
        else if ( std::ranges::any_of( parent.getSceneEntries(), [&sceneEntry]( const SceneEntry& entry )
        {
            return entry._scriptEnabled && entry._name == sceneEntry._name;
        } ) )
        {
            ret = std::make_shared<ScriptedScene>( context, parent, sceneEntry );
        }
        else
        {
            ret = std::make_shared<Scene>(context, parent, sceneEntry );
        }

        // Default scene is the first scene we load
        if (!_defaultScene)
        {
            _defaultScene = ret.get();
        }

        if (ret != nullptr)
        {
            _createdScenes.push_back(ret);
        }
    }
    
    return ret.get();
}

bool ScenePool::deleteScene(const I64 targetGUID)
{
    if (targetGUID != -1)
    {
        const I64 defaultGUID = _defaultScene ? _defaultScene->getGUID() : 0;
        const I64 activeGUID = _activeScene ? _activeScene->getGUID() : 0;

        if (targetGUID != defaultGUID)
        {
            if (targetGUID == activeGUID && defaultGUID != 0)
            {
                _parentProject.setActiveScene(_defaultScene);
            }
        }
        else
        {
            _defaultScene = nullptr;
        }

        LockGuard<SharedMutex> w_lock(_sceneLock);
        erase_if(_createdScenes, [&targetGUID](const auto& s) noexcept { return s->getGUID() == targetGUID; });

        return true;
    }

    return false;
}

vector<Str<256>> ScenePool::customCodeScenes(const bool sorted) const
{
    vector<Str<256>> scenes;
    for (const SceneList::SceneNameMap::value_type& it : SceneList::sceneNameMap())
    {
        scenes.push_back(it.second);
    }

    if (sorted)
    {
        eastl::sort(begin(scenes),
                    end(scenes),
                    [](const Str<256>& a, const Str<256>& b)
                    {
                        return a < b;
                    });
    }

    return scenes;
}

} //namespace Divide
