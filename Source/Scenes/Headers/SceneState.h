/*
   Copyright (c) 2018-2026 DIVIDE-Studio
   Copyright (c) 2009-2026 Ionut Cava

   This file is part of DIVIDE Framework.

   Permission is hereby granted, free of charge, to any person obtaining a copy
   of this software
   and associated documentation files (the "Software"), to deal in the Software
   without restriction,
   including without limitation the rights to use, copy, modify, merge, publish,
   distribute, sublicense,
   and/or sell copies of the Software, and to permit persons to whom the
   Software is furnished to do so,
   subject to the following conditions:

   The above copyright notice and this permission notice shall be included in
   all copies or substantial portions of the Software.

   THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
   IMPLIED,
   INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY, FITNESS FOR A
   PARTICULAR PURPOSE AND NONINFRINGEMENT.
   IN NO EVENT SHALL THE AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM,
   DAMAGES OR OTHER LIABILITY,
   WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM, OUT OF OR
   IN CONNECTION WITH THE SOFTWARE
   OR THE USE OR OTHER DEALINGS IN THE SOFTWARE.

 */

#pragma once
#ifndef DVD_SCENE_STATE_H_
#define DVD_SCENE_STATE_H_

#include "Scenes/Headers/SceneComponent.h"
#include "Scenes/Headers/SceneWind.h"
#include "Physics/Headers/PhysicsSceneSettings.h"
#include "Platform/Video/Headers/RenderAPIEnums.h"
#include "Rendering/PostFX/Headers/ToneMapSettings.h"
#include "Rendering/PostFX/Headers/ScreenSpaceShadowSettings.h"
#include "Rendering/PostFX/Headers/ViewEffects.h"

namespace Divide {

FWD_DECLARE_MANAGED_CLASS(AudioDescriptor);

enum class MusicType : U8 {
    TYPE_BACKGROUND = 0,
    COUNT
};

constexpr U8 GLOBAL_WATER_BODIES_COUNT = 5u;

struct WaterBodyData
{
    float4 _positionW = VECTOR4_ZERO;
    /// xyz = {width, depth, length}; w = shoreline width (0 = use terrain default)
    /// matches WaterPlane::extractWaterBodyData
    float4 _extents = VECTOR4_ZERO;

    bool operator==(const WaterBodyData& other) const = default;
};

[[nodiscard]] inline bool PointInsideWater( const WaterBodyData& water, const float3& point ) noexcept
{
    const float4& extents = water._extents;
    const float4& position = water._positionW;
    return extents.x > 0.f && extents.y > 0.f && extents.z > 0.f &&
           std::abs( point.x - position.x ) <= extents.x * 0.5f &&
           std::abs( point.z - position.z ) <= extents.z * 0.5f &&
           point.y < position.y && point.y > position.y - extents.y;
}

struct ProbeData
{
    // (w == 1) - enabled
    float4 _positionW = VECTOR4_ZERO;
    float4 _halfExtents = VECTOR4_ZERO;
};

struct FogDetails
{
    float4 _colourAndDensity = VECTOR4_ZERO;
    float4 _colourSunScatter = VECTOR4_ZERO;

    bool operator==(const FogDetails& other) const = default;
};

namespace XML
{
    class Node;
}

/// Reads a scene's `<fog>` (the height fog the shaders apply and volumetric scattering marches through).
/// Fields the XML lacks keep the values in defaults.
[[nodiscard]] FogDetails LoadSceneFog( const XML::Node& sceneTree, const FogDetails& defaults );
void SaveSceneFog( const XML::Node& sceneTree, const FogDetails& fog );

/// Reads `<options><worldAOCeiling>`. F32_MAX, meaning no ceiling, when the scene leaves it out or gets it wrong.
[[nodiscard]] F32 LoadSceneWorldAOCeiling( const XML::Node& sceneTree );
/// Writes the ceiling, or removes it when the scene has none.
void SaveSceneWorldAOCeiling( const XML::Node& sceneTree, F32 ceiling );

/// The fog's colour once the sky is dark. A scene without `<fogNightColour>` keeps one colour day and night.
[[nodiscard]] std::optional<FColour3> LoadSceneNightFogColour( const XML::Node& sceneTree );
void SaveSceneNightFogColour( const XML::Node& sceneTree, const std::optional<FColour3>& colour );
[[nodiscard]] FColour3 FogColourInDarkness( const FColour3& day, const std::optional<FColour3>& night, F32 darkness ) noexcept;

/// Reads a scene's `<savedState enabled="..." />`, see SceneState::saveLoadDisabled. A scene without it saves its state
[[nodiscard]] bool LoadSavedStateEnabled( const XML::Node& sceneTree );
void SaveSavedStateEnabled( const XML::Node& sceneTree, bool enabled );

/// A scene's overrides of `Configuration::rendering.reflection` for planar reflections. An empty field inherits the global value.
struct SceneReflectionSettings
{
    std::optional<bool> _includeDynamicObjects;

    /// Cube captures always use the global value. They are cached, so a moving object could stay in one after it has left.
    [[nodiscard]] bool includeDynamicObjects( const bool globalValue, const ReflectorType reflector ) const noexcept
    {
        return reflector == ReflectorType::PLANAR ? _includeDynamicObjects.value_or( globalValue ) : globalValue;
    }

    bool operator==( const SceneReflectionSettings& ) const = default;
};

/// Reads a scene's `<reflection>`. Invalid fields are left empty, so they inherit the global value.
[[nodiscard]] SceneReflectionSettings LoadSceneReflectionSettings( const XML::Node& sceneTree );
/// Writes only the fields the scene sets, and removes `<reflection>` when it sets none.
void SaveSceneReflectionSettings( const XML::Node& sceneTree, const SceneReflectionSettings& settings );

/// Reads `<weather><rain>`, clamped to [0, 1]. 0, meaning dry, when the scene leaves it out or gets it wrong.
[[nodiscard]] F32 LoadSceneRain( const XML::Node& sceneTree );
/// Writes the rain intensity, or removes it when the scene is dry.
void SaveSceneRain( const XML::Node& sceneTree, F32 intensity );

class Scene;
class LightPool;
class RenderPass;

/// Contains all the information needed to render the scene: camera position,
/// render state, etc
class SceneRenderState : public SceneComponent {
   public:
    enum class RenderOptions : U16 {
        /// Show/hide axis aligned bounding boxes
        RENDER_AABB = toBit(1),
        /// Show/hide oriented bounding boxes
        RENDER_OBB = toBit(2),
        /// Show/hide bounding spheres
        RENDER_BSPHERES = toBit(3),
        /// Show/hide custom IMPrimitive elements
        RENDER_CUSTOM_PRIMITIVES = toBit(4),
        /// Show/hide geometry
        RENDER_GEOMETRY = toBit(5),
        /// Render skeletons for animated geometry
        RENDER_SKELETONS = toBit(6),
        /// Render wireframe for all scene geometry
        RENDER_WIREFRAME = toBit(7),
        SELECTION_GIZMO = toBit(8),
        ALL_GIZMOS = toBit(9),
        /// Show/hide the shapes that physics uses
        RENDER_COLLIDERS = toBit(10),
        COUNT = 10
    };

    explicit SceneRenderState(Scene& parentScene) noexcept;

    void renderMask(U16 mask);
    void enableOption(RenderOptions option) noexcept;
    void disableOption(RenderOptions option) noexcept;
    void toggleOption(RenderOptions option) noexcept;
    void toggleOption(RenderOptions option, bool state) noexcept;
    [[nodiscard]] bool isEnabledOption(RenderOptions option) const noexcept;

    PROPERTY_RW(F32, generalVisibility, 1000.0f);
    PROPERTY_RW(F32, grassVisibility, 1000.0f);
    PROPERTY_RW(F32, treeVisibility, 1000.0f);
    /// World AO leaves out static geometry above this world height, so a roof over the whole scene does not cover the ground below it.
    /// Surfaces above it count as open to the sky.
    PROPERTY_RW(F32, worldAOCeiling, F32_MAX);
    /// In [0, 1]. Wets the surfaces that world AO leaves open to the sky. Falling drops are particle emitters.
    PROPERTY_RW(F32, rainIntensity, 0.f);
    PROPERTY_RW(U8, renderPass, 0u);
    PROPERTY_RW(FogDetails, fogDetails);
    PROPERTY_RW(std::optional<FColour3>, nightFogColour);
    PROPERTY_RW(SceneToneMapSettings, toneMapSettings);
    PROPERTY_RW(SceneScreenSpaceShadowSettings, screenSpaceShadowSettings);
    PROPERTY_RW(SceneReflectionSettings, reflectionSettings);
    PROPERTY_RW(I64, singleNodeRenderGUID, -1);
    [[nodiscard]] vec4<U16>& lodThresholds() noexcept { return _lodThresholds; }
    [[nodiscard]] vec4<U16> lodThresholds(RenderStage stage = RenderStage::DISPLAY) const noexcept;

  protected:
    vec4<U16> _lodThresholds;
    U16 _stateMask = 0u;
};

DIVIDE_ENUM_FLAGS(SceneRenderState::RenderOptions);

class Camera;

enum class MoveDirection : I8
{
    NONE = 0,
    NEGATIVE = -1,
    POSITIVE = 1
};

struct MoveDirectionRequest
{
    U8 _speedPercentage = 0u; ///< 0...255 maps to 0...100%
    MoveDirection _direction = MoveDirection::NONE;
};

/// The request for an analogue axis. Movement starts outside the dead zone, and an axis at either end is full speed.
[[nodiscard]] constexpr MoveDirectionRequest AxisMoveRequest( const I16 value, const I16 deadZone, const MoveDirection positiveDirection ) noexcept
{
    // The lowest value has no positive counterpart, so measure in 32 bits
    const I32 magnitude = std::min<I32>( value < 0 ? -static_cast<I32>(value) : value, I16_MAX );
    if ( magnitude <= deadZone )
    {
        return { ._speedPercentage = 255u, ._direction = MoveDirection::NONE };
    }

    const bool positive = (value > 0) == (positiveDirection == MoveDirection::POSITIVE);
    return
    {
        ._speedPercentage = static_cast<U8>(magnitude * 255 / I16_MAX),
        ._direction = positive ? MoveDirection::POSITIVE : MoveDirection::NEGATIVE
    };
}

struct MovementStack
{
    std::array<MoveDirectionRequest, 2> _directions;

    [[nodiscard]] inline MoveDirectionRequest top() const noexcept
    {
        return _directions[0];
    }

    [[nodiscard]] inline F32 topValue() const noexcept
    {
        const MoveDirectionRequest& direction = top();
        return (direction._speedPercentage / 255.f) * to_base(direction._direction);
    }

    void push( const MoveDirectionRequest direction ) noexcept
    {
        _directions[1] = _directions[0];
        _directions[0] = direction;
    }

    void pop() noexcept
    {
        _directions[0] = _directions[1];
        _directions[1] = {};
    }

    void reset() noexcept
    {
        _directions.fill({});
    }
};

struct SceneStatePerPlayer {
    void resetMoveDirections() noexcept;
    void resetAll() noexcept;

    /// Post effects of this player's view only. Change them on the main thread, which reads them while it records the view.
    PROPERTY_RW(ViewEffects, viewEffects);
    PROPERTY_RW(bool, cameraUnderwater, false);
    PROPERTY_RW(bool, cameraUpdated, false);

    MovementStack _moveFB;
    MovementStack _moveLR;
    MovementStack _moveUD;
    MovementStack _angleUD;
    MovementStack _angleLR;
    MovementStack _roll;
    MovementStack _zoom;

    POINTER_RW(Camera, overrideCamera, nullptr);
};

using WaterBodyDataContainer = std::array<WaterBodyData, GLOBAL_WATER_BODIES_COUNT>;

/// Everything that makes each scene unique: background music, wind, shadow tuning, physics settings,
/// per-player camera movement and the render state (visibility ranges, fog, bounding box and skeleton display).
class SceneState : public SceneComponent {
   public:
    /// Background music map : trackName - track
    using MusicPlaylist = hashMap<U64, Handle<AudioDescriptor>>;

    explicit SceneState(Scene& parentScene);

    void onPlayerAdd(const U8 index) noexcept { onPlayerRemove(index); }

    inline void onPlayerRemove(const U8 index) noexcept { _playerState[index].resetAll(); }

    [[nodiscard]] inline SceneStatePerPlayer& playerState() noexcept { return _playerState[playerPass()]; }
    [[nodiscard]] inline const SceneStatePerPlayer& playerState() const noexcept { return _playerState[playerPass()]; }

    [[nodiscard]] inline SceneStatePerPlayer& playerState(const U8 index) noexcept { return _playerState[index]; }
    [[nodiscard]] inline const SceneStatePerPlayer& playerState(const U8 index) const noexcept { return _playerState[index]; }

    [[nodiscard]] inline SceneRenderState& renderState() noexcept { return _renderState; }
    [[nodiscard]] inline const SceneRenderState& renderState() const noexcept { return _renderState; }

    [[nodiscard]] inline MusicPlaylist& music(const MusicType type) noexcept { return _music[to_U32(type)]; }
    [[nodiscard]] inline const MusicPlaylist& music(const MusicType type) const noexcept { return _music[to_U32(type)]; }

    [[nodiscard]] inline WaterBodyDataContainer& waterBodies() noexcept { return _waterBodies; }
    [[nodiscard]] inline const WaterBodyDataContainer& waterBodies() const noexcept { return _waterBodies; }

    PROPERTY_RW(U8, playerPass, 0u);
    PROPERTY_RW(bool, saveLoadDisabled, false); // the scene starts from its files; an older saved state is left alone
    PROPERTY_RW(F32, windSpeed, DEFAULT_WIND_SPEED);
    PROPERTY_RW(F32, windDirX, 0.1f);
    PROPERTY_RW(F32, windDirZ, 0.7f);
    PROPERTY_RW(WindGustSettings, windGusts);
    PROPERTY_RW(F32, lightBleedBias, 0.2f);
    PROPERTY_RW(F32, minShadowVariance, 0.0000001f);
    PROPERTY_RW(bool, screenshotRequestQueued, false);
    PROPERTY_RW(PhysicsSceneSettings, physicsSettings);
    PROPERTY_RW(bool, physicsPlayToolsEnabled, false); ///< Editor builds only

protected:
    SceneRenderState _renderState;
    std::array<MusicPlaylist, to_base(MusicType::COUNT)> _music;
    std::array<SceneStatePerPlayer, Config::MAX_LOCAL_PLAYER_COUNT> _playerState;
    WaterBodyDataContainer _waterBodies;
};

FWD_DECLARE_MANAGED_CLASS(SceneState);

}  // namespace Divide

#endif //DVD_SCENE_STATE_H_
