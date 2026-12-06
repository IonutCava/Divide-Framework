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
/// tick: findNode searches the scene graph, the other calls do not. A handle
/// stays valid while its node lives; the owner must not keep calling into the
/// script after it removes nodes the script has resolved. Calls with an
/// invalid handle, or a light call on a node without a light, do nothing.
class SceneScriptBindings
{
public:
    explicit SceneScriptBindings( SceneGraph& sceneGraph );

    /// The bindings must outlive the script they are registered with.
    void registerWith( Script& script );

    [[nodiscard]] I32 findNode( const std::string& name );
    [[nodiscard]] std::vector<D64> getPosition( I32 handle ) const;
    void setPosition( I32 handle, D64 x, D64 y, D64 z ) const;
    void setRotation( I32 handle, D64 yaw, D64 pitch, D64 roll ) const;
    void setScale( I32 handle, D64 x, D64 y, D64 z ) const;
    void setLightColour( I32 handle, D64 r, D64 g, D64 b ) const;
    void setLightIntensity( I32 handle, D64 intensity ) const;
    void setLightRange( I32 handle, D64 range ) const;

private:
    struct NodeEntry
    {
        SceneGraphNode* _node{ nullptr };
        TransformComponent* _transform{ nullptr };
        Light* _light{ nullptr };
    };

    [[nodiscard]] const NodeEntry* entry( I32 handle ) const noexcept;

private:
    vector<NodeEntry> _nodes;
    SceneGraph& _sceneGraph;
};

} //namespace Divide

#endif //DVD_SCRIPTING_SCENE_SCRIPT_BINDINGS_H_
