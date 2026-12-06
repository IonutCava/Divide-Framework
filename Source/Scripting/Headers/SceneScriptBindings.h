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
///   findNode(name)                     -> handle, or -1 if no node has that name
///   getPosition(handle)                -> f64vector [x, y, z], local space, including
///                                         a position set earlier in the same frame
///   setPosition(handle, x, y, z)       local space, metres
///   setRotation(handle, yaw, pitch, roll)   degrees
///   setScale(handle, x, y, z)
///   setLightColour(handle, r, g, b)    point, spot or directional light
///   setLightIntensity(handle, value)
///   setLightRange(handle, metres)
///
/// Resolve handles once (for example at script load) and reuse them every
/// tick: findNode searches the scene graph, the other calls do not. When a
/// resolved node is destroyed its handle becomes invalid; when it loses its
/// light, light calls on it do nothing. Calls with an invalid handle, or a
/// light call on a node without a light, do nothing.
class SceneScriptBindings
{
public:
    /// With no scene graph, findNode finds nothing and every handle is invalid
    explicit SceneScriptBindings( SceneGraph* sceneGraph );

    /// The bindings must outlive the script they are registered with.
    void registerWith( Script& script );

    [[nodiscard]] I32 findNode( const std::string& name );
    [[nodiscard]] std::vector<D64> getPosition( I32 handle );
    void setPosition( I32 handle, D64 x, D64 y, D64 z );
    void setRotation( I32 handle, D64 yaw, D64 pitch, D64 roll );
    void setScale( I32 handle, D64 x, D64 y, D64 z );
    void setLightColour( I32 handle, D64 r, D64 g, D64 b );
    void setLightIntensity( I32 handle, D64 intensity );
    void setLightRange( I32 handle, D64 range );

    /// Names of every call registerWith exposes to scripts
    [[nodiscard]] static std::span<const char* const> CallNames() noexcept;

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
