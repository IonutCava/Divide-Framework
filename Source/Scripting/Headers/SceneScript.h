// Copyright (c) 2026 DIVIDE-Studio

#pragma once
#ifndef DVD_SCRIPTING_SCENE_SCRIPT_H_
#define DVD_SCRIPTING_SCENE_SCRIPT_H_

#include "SceneScriptBindings.h"
#include "Script.h"

namespace Divide
{
namespace XML
{
    class Node;
}

class SceneScript final
{
public:
    /// Project config.xml opts in by exact folder name with `<sceneScripts><scene>Name</scene></sceneScripts>`.
    [[nodiscard]] static bool EnabledFor( const XML::Node& projectConfig, std::string_view sceneName ) noexcept;

    SceneScript( const ResourcePath& sceneDirectory, SceneGraph* graph );
    bool update( U64 deltaTimeUS );
    [[nodiscard]] bool evaluated() const noexcept
    {
        return _evaluated;
    }

private:
    // The VM holds callbacks into the bindings until it is destroyed.
    SceneScriptBindings _bindings;
    Script _script;
    Script::FunctionHandle _update{};
    bool                   _evaluated{ false };
};
}

#endif //DVD_SCRIPTING_SCENE_SCRIPT_H_
