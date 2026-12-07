// Copyright (c) 2026 DIVIDE-Studio

#pragma once
#ifndef DVD_SCRIPTING_SCENE_SCRIPT_BINDINGS_H_
#define DVD_SCRIPTING_SCENE_SCRIPT_BINDINGS_H_

namespace Divide {

class Light;
class Script;
class SceneGraph;
class SceneGraphNode;
class TransformComponent;

/// Generic scene-node functions for scripts. Every node is addressed the same
/// way, so moving a light and moving a box use the same calls:
///
///   findNode(name)                          -> handle, or -1 if no node has that name
///   getPosition(handle)                     -> vector, local space, including a
///                                              position set earlier in the same frame
///   setPosition(handle, position)           vector, local space, metres
///   setRotation(handle, yaw, pitch, roll)   degrees
///   setScale(handle, scale)                 vector
///   setLightColour(handle, colour)          vector (r, g, b); point, spot or directional light
///   setLightIntensity(handle, value)
///   setLightRange(handle, metres)
///
/// Resolve handles once (for example when the script body runs) and reuse them
/// every tick: findNode searches the scene graph, the other calls do not and
/// allocate nothing. When a resolved node is destroyed its handle becomes
/// invalid; when it loses its light, light calls on it do nothing. Calls with
/// an invalid handle, or a light call on a node without a light, do nothing.
class SceneScriptBindings
{
public:
    /// With no scene graph, findNode finds nothing and every handle is invalid
    explicit SceneScriptBindings( SceneGraph* sceneGraph );

    /// The bindings must outlive the script they are registered with.
    bool registerWith( Script& script );

    [[nodiscard]] I32 findNode( eastl::string_view name );
    [[nodiscard]] vec3<F32> getPosition( I32 handle );
    void setPosition( I32 handle, vec3<F32> position );
    void setRotation( I32 handle, F32 yaw, F32 pitch, F32 roll );
    void setScale( I32 handle, vec3<F32> scale );
    void setLightColour( I32 handle, vec3<F32> colour );
    void setLightIntensity( I32 handle, F32 intensity );
    void setLightRange( I32 handle, F32 range );

    /// Names of every call registerWith exposes to scripts
    [[nodiscard]] static eastl::span<const char* const> CallNames() noexcept;

private:
    struct NodeEntry
    {
        I64 _guid{ -1 };
        SceneGraphNode* _node{ nullptr };
        TransformComponent* _transform{ nullptr };
        Light* _light{ nullptr };
    };

    [[nodiscard]] const NodeEntry* entry( I32 handle );
    /// Re-resolves cached node and component pointers after a node is destroyed or loses a component
    void refreshNodes();

private:
    vector<NodeEntry> _nodes;
    U64 _structureRevision{ 0u };
    SceneGraph* _sceneGraph{ nullptr };
};

} //namespace Divide

#endif //DVD_SCRIPTING_SCENE_SCRIPT_BINDINGS_H_
