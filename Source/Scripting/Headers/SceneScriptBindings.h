// Copyright (c) 2026 DIVIDE-Studio

#pragma once
#ifndef DVD_SCRIPTING_SCENE_SCRIPT_BINDINGS_H_
#define DVD_SCRIPTING_SCENE_SCRIPT_BINDINGS_H_

namespace Divide {

class Light;
struct RectangleEmitter;
class Script;
class SceneGraph;
class SceneSounds;
class SceneGraphNode;
class TransformComponent;

/// Scene functions for scripts. Every node is addressed the same
/// way, so moving a light and moving a box use the same calls:
///
///   findNode(name)                          -> handle, or -1 if no node has that name
///   getPosition(handle)                     -> vector, local space, including a
///                                              position set earlier in the same frame
///   setPosition(handle, position)           vector, local space, metres
///   setRotation(handle, yaw, pitch, roll)   degrees
///   setScale(handle, scale)                 vector; unequal components make the node
///                                              scale non-uniformly
///   getEmissive(handle)                     -> current linear RGB factor before texturing
///   setEmissive(handle, colour)             absolute linear RGB, finite and non-negative, HDR allowed
///   setLightColour(handle, colour)          vector (r, g, b), each channel in [0, 1];
///                                              point, spot or directional light
///   getLightIntensity(handle)               -> current light intensity
///   setLightIntensity(handle, value)        independent of rectangle radiance
///   setLightRange(handle, metres)
///   getRectangleRadiance(handle)            -> colour multiplier for an active
///                                              rectangular emitter, otherwise zero
///   setRectangleRadiance(handle, value)     finite, non-negative, in float range
///   fadeToBlack(seconds)                  -> true if started, holds black until reversed
///   fadeFromBlack(seconds)                -> true if reversing this scene's fade
///
///   getCameraPosition()                   -> the first player camera's world position, zero while the script body runs
///   preloadSound(name)                    loads assets/sounds/<name> for playSound and playSoundAt ahead of use
///   playSound(name, volume)               -> true if a one-shot without a position started; volume in [0, 1]
///   playSoundAt(name, position, volume)   -> true if a one-shot at a world position started
///   loopSound(name, volume)               starts or updates a loop without a position
///   loopSoundAt(name, position, volume)   starts or updates a loop at a world position
///   stopLoop(name)                        stops and unloads it; set the volume to 0 to keep it ready
///
/// A name has one voice as a one-shot and one as a loop, so replaying a one-shot restarts it. One-shots
/// return false while the script body runs. Loops requested there start on the scene's first tick. A hot
/// reload keeps loops that the new body does not mention. Unknown files log one error and stay silent.
/// A body that fails to reload has still started or stopped its loops. Non-finite volumes and positions are
/// ignored. Positional sounds are heard from the first player's camera.
///
/// Fades take positive finite seconds of simulation time. Inactive scenes, calls
/// during a project transition and calls while the script body runs (at load or
/// hot reload) return false. Invalid durations raise a Luau error.
///
/// Resolve handles once (for example when the script body runs) and reuse them
/// every tick: findNode searches the scene graph, the other calls do not and
/// allocate nothing. Destroyed nodes invalidate their handles. For invalid
/// handles or missing components or materials, getters return zero and setters
/// do nothing. Retain the initial values before animating them.
class SceneScriptBindings
{
public:
    /// With no scene graph, findNode finds nothing and every handle is invalid
    explicit SceneScriptBindings( SceneGraph* sceneGraph );
    ~SceneScriptBindings();

    /// Call once per simulation tick of the active scene, before the script's own update
    void onTick();

    /// The bindings must outlive the script they are registered with.
    bool registerWith( Script& script );

    /// Publish initialization writes only if the entire scene body evaluates successfully.
    [[nodiscard]] bool evaluateBody( Script& script );

    [[nodiscard]] I32 findNode( std::string_view name );
    [[nodiscard]] vec3<F32> getPosition( I32 handle );
    void setPosition( I32 handle, vec3<F32> position );
    void setRotation( I32 handle, F32 yaw, F32 pitch, F32 roll );
    void setScale( I32 handle, vec3<F32> scale );
    [[nodiscard]] vec3<F32> getEmissive( I32 handle );
    void setEmissive( I32 handle, vec3<F32> colour );
    /// Each channel must be finite and in [0, 1]. For a live light anything else throws
    /// std::invalid_argument, which scripts see as a Luau error; without a live light the call does nothing.
    void setLightColour( I32 handle, vec3<F32> colour );
    [[nodiscard]] F32 getLightIntensity( I32 handle );
    void setLightIntensity( I32 handle, F32 intensity );
    void setLightRange( I32 handle, F32 range );
    [[nodiscard]] F32 getRectangleRadiance( I32 handle );
    /// Invalid radiance raises a Luau error only for an active rectangle.
    void setRectangleRadiance( I32 handle, D64 radiance );

    /// Names of every call registerWith exposes to scripts
    [[nodiscard]] static std::span<const char* const> CallNames() noexcept;

private:
    [[nodiscard]] bool fade( const Script& script, bool toBlack, D64 seconds ) const;

    [[nodiscard]] vec3<F32> getCameraPosition( const Script& script ) const;

    struct NodeEntry
    {
        I64 _guid{ -1 };
        /// SceneGraph::structureRevision() when this entry's pointers were last resolved
        U64 _revision{ 0u };
        SceneGraphNode* _node{ nullptr };
        TransformComponent* _transform{ nullptr };
        Light* _light{ nullptr };
    };

    /// Re-resolves the handle's cached node and component pointers if a node was destroyed or
    /// gained or lost a component since they were resolved
    [[nodiscard]] const NodeEntry* entry( I32 handle );
    [[nodiscard]] RectangleEmitter* activeRectangle( I32 handle );

private:
    struct InitialValues
    {
        I32 _handle{ -1 };
        std::optional<float3> _position;
        std::optional<float3> _rotation;
        std::optional<float3> _scale;
        std::optional<float3> _emissive;
        std::optional<float3> _colour;
        std::optional<F32> _intensity;
        std::optional<F32> _range;
        std::optional<F32> _radiance;
    };

    using InitialWrites = fixed_vector<InitialValues, 32, true>;
    [[nodiscard]] InitialValues& initialValues( I32 handle );
    InitialWrites* _initialWrites{ nullptr };
    vector<NodeEntry> _nodes;
    /// Null without a scene graph
    std::unique_ptr<SceneSounds> _sounds;
    SceneGraph* _sceneGraph{ nullptr };
    /// False until the first tick: the script body runs while the scene loads, before it has players or a camera
    bool _ticked{ false };
};

} //namespace Divide

#endif //DVD_SCRIPTING_SCENE_SCRIPT_BINDINGS_H_
