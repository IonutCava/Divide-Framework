// Copyright (c) 2026 DIVIDE-Studio

#pragma once
#ifndef DVD_SCRIPTING_SCENE_SCRIPT_BINDINGS_H_
#define DVD_SCRIPTING_SCENE_SCRIPT_BINDINGS_H_

#include "Rendering/PostFX/Headers/ViewEffects.h"

namespace Divide {

class Light;
struct RectangleEmitter;
class Script;
class SceneGraph;
class SceneSounds;
class SceneGraphNode;
class HeatHazeComponent;
class TransformComponent;

/// Scene functions for scripts. Every node is addressed the same
/// way, so moving a light and moving a box use the same calls:
///
///   spawnDecal(name, position, yawPitchRoll, size, seconds, handle, variant) -> accepted for this fixed step
///     Use a loaded definition, degrees, metres and a sheet cell. Handle -1 selects world coordinates,
///     otherwise the pose is relative to the node. Zero seconds lasts until removal or eviction.
///     Always false when decals are off, as in headless runs, so gameplay must not depend on the result.
///   findNode(name)                          -> handle, or -1 if no node has that name
///   getPosition(handle)                     -> vector, local space, including a
///                                              position set earlier in the same frame
///   setPosition(handle, position)           vector, local space, metres
///   setRotation(handle, yaw, pitch, roll)   degrees
///   setScale(handle, scale)                 vector; unequal components make the node
///                                              scale non-uniformly
///   snapTransform(handle)                   draws the node and everything below it at the pose
///                                              set before this call, without a blend from the
///                                              last tick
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
///   setPlayerDepthOfField(player, strength, focus, near, far)
///                                              near and far are vectors: start and range in
///                                              metres, then the largest radius as a share of
///                                              the view's height; see ViewDepthOfField
///   setPlayerBokeh(player, highlights, rim, catEye, blades)
///                                              -> true if that player's depth of field is still
///                                              the one this script set. It then blurs like a lens
///                                              until it is set again; see DepthOfFieldBlur
///   setPlayerMotionBlur(player, strength)
///   setPlayerNoise(player, strength)
///   setPlayerVignette(player, strength, colour)
///   setPlayerUnderwater(player, strength)
///   setPlayerFade(player, strength, colour)  covers that player's view only
///   clearPlayerEffect(player, name)         name as in the calls above, such as "Noise"
///   clearPlayerEffects(player)
///   getLocaleString(key)                    -> localised text for key (engine + active project override), or nil if missing
///   getCameraPosition()                     -> the first player camera's world position, zero while the script body runs
///   preloadSound(name)                      loads assets/sounds/<name> for playSound and playSoundAt ahead of use
///   playSound(name, volume)                 -> true if a one-shot without a position started; volume in [0, 1]
///   playSoundAt(name, position, volume)     -> true if a one-shot at a world position started
///   loopSound(name, volume)                 starts or updates a loop without a position
///   loopSoundAt(name, position, volume)     starts or updates a loop at a world position
///   stopLoop(name)                          stops and unloads it; set the volume to 0 to keep it ready
///
/// Player effects replace the shared ones in one local player's view, counted from 0.
/// Call them when a value changes; there is no need to repeat them. A value lasts until
/// the script changes or clears it, one of its calls fails, it is reloaded or destroyed,
/// the simulation is reset, or the player or the scene goes. The effect is then unset
/// again, and after a reset a script that keeps running has to set it anew. C++ code
/// writes the same values: the last write wins, and clearing leaves a newer C++ value
/// alone, so give each value one owner. Strengths are clamped to [0, 1] and colours are linear RGB in
/// [0, 1]. The calls return false while that player is not in the game and while the
/// script body runs. Other bad input raises a Luau error, which is logged once.
///
/// Bursts take a positive U32 count and return false for invalid numbers, unavailable
/// emitters and calls during load or reload. Requests combine on the next nonzero
/// simulation step. Particles beyond the available capacity are dropped.
///
/// A name has one voice as a one-shot and one as a loop, so replaying a one-shot restarts it. One-shots
/// return false while the script body runs. Loops requested there start on the scene's first tick. A hot
/// reload keeps loops that the new body does not mention. Unknown files log one error and stay silent.
/// A body that fails to reload has still started or stopped its loops. Non-finite volumes and positions are
/// ignored. Positional sounds are heard from the first player's camera. A name can hold folders, but it cannot
/// leave assets/sounds. Only the SDL_mixer backend plays these sounds.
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
/// During load, animation writes take effect together if the entire body succeeds.
/// Crossfades and layers run during simulation. In the script body they return false or do nothing.
/// Destroyed nodes invalidate their handles. For invalid
/// handles or missing components or materials, getters return zero and setters
/// do nothing. Retain the initial values before animating them.
class SceneScriptBindings
{
public:
    /// Returns nullptr for a player who is not in the game
    using FindPlayerEffects = DELEGATE<ViewEffects*, PlayerIndex>;

    /// With no scene graph, findNode finds nothing and every handle is invalid. Player effects are those of the graph's
    /// scene unless `findPlayerEffects` is set.
    explicit SceneScriptBindings( SceneGraph* sceneGraph, FindPlayerEffects&& findPlayerEffects = {} );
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
    void snapTransform( I32 handle );
    [[nodiscard]] vec3<F32> getEmissive( I32 handle );
    void setEmissive( I32 handle, FColour3 colour );
    /// Each channel must be finite and in [0, 1]. For a live light anything else throws
    /// std::invalid_argument, which scripts see as a Luau error; without a live light the call does nothing.
    void setLightColour( I32 handle, FColour3 colour );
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
    [[nodiscard]] F32 getHeatHazeStrength( I32 handle );
    void setHeatHazeStrength( I32 handle, F32 strength );
    void setHeatHazeEnabled( I32 handle, bool enabled );

    /// Names of every call registerWith exposes to scripts
    [[nodiscard]] static std::span<const char* const> CallNames() noexcept;

private:
    [[nodiscard]] bool emitParticleBurst( const Script& script, D64 handle, D64 count );
    [[nodiscard]] bool fade( const Script& script, bool toBlack, D64 seconds ) const;
    [[nodiscard]] ViewEffects* findPlayerEffects( PlayerIndex idx ) const;
    /// nullptr if that player's view cannot change now
    [[nodiscard]] ViewEffects* playerEffects( const Script& script, I32 player );
    template<typename Change>
    [[nodiscard]] bool changePlayerEffects( const Script& script, I32 player, Change&& change );
    [[nodiscard]] bool clearPlayerEffects( const Script& script, I32 player, std::string_view name );
    /// Unsets every value the script set, in every view
    void releasePlayerEffects();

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
    [[nodiscard]] HeatHazeComponent* heatHaze( I32 handle );

private:
    struct InitialValues
    {
        I32 _handle{ -1 };
        std::optional<float3> _position;
        std::optional<float3> _rotation;
        std::optional<float3> _scale;
        std::optional<FColour3> _emissive;
        std::optional<FColour3> _colour;
        std::optional<F32> _intensity;
        std::optional<F32> _range;
        std::optional<F32> _radiance;
        std::optional<F32> _hazeStrength;
        std::optional<bool> _hazeEnabled;
        bool _snapsTransform{ false };
    };

    struct InitialWrites;
    struct InitialPlayback;
    [[nodiscard]] InitialPlayback& initialPlayback( SceneGraphNode* node );
    [[nodiscard]] InitialValues& initialValues( I32 handle );
    /// What the script set last, to tell its values from those of others. A simulation reset, or a player replaced with
    /// no call in between, keeps the old record, so an equal value from a second owner still ends with the script.
    std::array<ViewEffects, Config::MAX_LOCAL_PLAYER_COUNT> _writtenEffects;
    InitialWrites* _initialWrites{ nullptr };
    vector<NodeEntry> _nodes;
    FindPlayerEffects _findPlayerEffects;
    std::unique_ptr<SceneSounds> _sounds; ///< Null without a scene graph
    SceneGraph* _sceneGraph{ nullptr };
    bool _ticked{ false }; ///< The script body runs while the scene loads, before it has players or a camera
};

} //namespace Divide

#endif //DVD_SCRIPTING_SCENE_SCRIPT_BINDINGS_H_
