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
class HeatHazeComponent;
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
///   getHeatHazeStrength(handle)             -> metres, zero without a heat haze volume
///   setHeatHazeStrength(handle, metres)     clamped to the supported range
///   setHeatHazeEnabled(handle, enabled)
///   emitParticleBurst(handle, count)        -> true if queued on an active, enabled particle emitter
///   fadeToBlack(seconds)                  -> true if started, holds black until reversed
///   fadeFromBlack(seconds)                -> true if reversing this scene's fade
///
/// Bursts take a positive U32 count and return false for invalid numbers, unavailable
/// emitters and calls during load or reload. Requests combine on the next nonzero
/// simulation step. Particles beyond the available capacity are dropped.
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
    [[nodiscard]] F32 getHeatHazeStrength( I32 handle );
    void setHeatHazeStrength( I32 handle, F32 strength );
    void setHeatHazeEnabled( I32 handle, bool enabled );

    /// Names of every call registerWith exposes to scripts
    [[nodiscard]] static std::span<const char* const> CallNames() noexcept;

private:
    [[nodiscard]] bool emitParticleBurst( const Script& script, D64 handle, D64 count );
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
    [[nodiscard]] HeatHazeComponent* heatHaze( I32 handle );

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
        std::optional<F32> _hazeStrength;
        std::optional<bool> _hazeEnabled;
    };

    using InitialWrites = fixed_vector<InitialValues, 32, true>;
    [[nodiscard]] InitialValues& initialValues( I32 handle );
    InitialWrites* _initialWrites{ nullptr };
    vector<NodeEntry> _nodes;
    SceneGraph* _sceneGraph{ nullptr };
};

} //namespace Divide

#endif //DVD_SCRIPTING_SCENE_SCRIPT_BINDINGS_H_
