// Copyright (c) 2026 DIVIDE-Studio

#pragma once
#ifndef DVD_SCRIPTING_SCENE_SCRIPT_BINDINGS_H_
#define DVD_SCRIPTING_SCENE_SCRIPT_BINDINGS_H_

namespace Divide {

class Light;
struct RectangleEmitter;
class Script;
class SceneGraph;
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
/// Fades take positive finite seconds of simulation time. Inactive scenes, calls
/// during a project transition and calls while the script body runs (at load or
/// hot reload) return false. Invalid durations raise a Luau error.
///
///   playAnimation(handle, name)             -> true if the character changed clip; false if
///                                              it has no clip with that name
///   setAnimationPlaying(handle, playing)    bool; false pauses on the current frame
///   setAnimationSpeed(handle, speed)        1 is the clip's own speed
///   setAnimationReverse(handle, reverse)    bool
///   setAnimationTimeOffset(handle, seconds) added to the clip time, so that copies of one
///                                              character need not move in step
///   crossfadeAnimation(handle, name, seconds) -> like playAnimation, but blends into the new clip
///   playAnimationLayer(handle, layer, name, joint, seconds, looping)
///                                           -> true if the clip now plays over the current one.
///                                              Layers go from 1 to 3 and higher ones win. joint
///                                              limits the layer to that joint and everything
///                                              below it; "" covers the whole character. The layer
///                                              fades in over the seconds, and a clip that does not
///                                              loop fades out at its end. Until every layer ends,
///                                              all submeshes follow the first one. false if the
///                                              character lacks the clip or the joint
///                                              A looping clip that already plays on the layer
///                                              plays on, so this is safe to call in every tick
///   stopAnimationLayer(handle, layer, seconds) fades the layer out
///
/// Fades run on simulation time and hold while the character is paused. A zero fade switches at once.
/// Animation calls act on the whole character that owns the node: its mesh root and every
/// submesh under it, so parts such as a held prop stay in step. Speeds, time offsets and fades must be
/// finite, non-negative and in float range; for a live node anything else throws
/// std::invalid_argument, and so does a layer outside its range. Invalid handles do nothing,
/// including for out-of-range numbers.
///
/// Resolve handles once (for example when the script body runs) and reuse them
/// every tick. findNode searches the scene graph. Animation controls walk the
/// owning character and stop at nested meshes. Starting a blend allocates.
/// Destroyed nodes invalidate their handles. For invalid
/// handles or missing components or materials, getters return zero and setters
/// do nothing. Retain the initial values before animating them.
class SceneScriptBindings
{
public:
    /// With no scene graph, findNode finds nothing and every handle is invalid
    explicit SceneScriptBindings( SceneGraph* sceneGraph );

    /// The bindings must outlive the script they are registered with.
    bool registerWith( Script& script );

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
    [[nodiscard]] bool playAnimation( I32 handle, std::string_view name );
    void setAnimationPlaying( I32 handle, bool playing );
    void setAnimationSpeed( I32 handle, D64 speed );
    void setAnimationReverse( I32 handle, bool reverse );
    void setAnimationTimeOffset( I32 handle, D64 seconds );
    [[nodiscard]] bool crossfadeAnimation( I32 handle, std::string_view name, D64 seconds );
    [[nodiscard]] bool playAnimationLayer( I32 handle, I32 layer, std::string_view name, std::string_view joint, D64 seconds, bool looping );
    void stopAnimationLayer( I32 handle, I32 layer, D64 seconds );

    /// Names of every call registerWith exposes to scripts
    [[nodiscard]] static std::span<const char* const> CallNames() noexcept;

private:
    [[nodiscard]] bool fade( const Script& script, bool toBlack, D64 seconds ) const;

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
    vector<NodeEntry> _nodes;
    SceneGraph* _sceneGraph{ nullptr };
};

} //namespace Divide

#endif //DVD_SCRIPTING_SCENE_SCRIPT_BINDINGS_H_
