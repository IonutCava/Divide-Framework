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
#ifndef DVD_SIMULATION_BASELINE_H_
#define DVD_SIMULATION_BASELINE_H_

#include "Core/Math/Headers/MathVectors.h"
#include "Core/Math/Headers/TransformInterface.h"
#include "Core/TemplateLibraries/Headers/Vector.h"
#include "EngineConfig.h"

namespace Divide
{

enum class ComponentType : U32;

enum class SimulationState : U8
{
    STOPPED = 0,
    PLAYING,
    PAUSED,
    COUNT
};

enum class SimulationResetPolicy : U8
{
    NONE = 0,     // holds no state the simulation changes
    AUTHORED,     // authored values, captured in the baseline and restored from it
    RUNTIME,      // runtime-only state, cleared by its system's reset hook
    UNSUPPORTED,  // known gap: simulation changes are not reset yet
    COUNT
};

enum class SceneDefaultsField : U8
{
    TIME_HOUR = 0,
    TIME_MINUTE,
    SUN_DAY,
    SUN_MONTH,
    DAY_NIGHT_SPEED_FACTOR,
    COUNT
};

[[nodiscard]] SimulationResetPolicy ResetPolicyFor( ComponentType type ) noexcept;

/// Local values of a node without what the simulation did to it.
/// The two differ if a game save restored an edit that the scene file does not have
struct AuthoredTransform
{
    TransformValues _default; ///< What a reset restores
    TransformValues _edit;    ///< What the saved scene state keeps, or the default without an edit

    bool operator==( const AuthoredTransform& other ) const = default;
};

class SimulationBaseline
{
  public:
    struct PlayerCameraDefault
    {
        quatf  _orientation;
        float3 _eye;
        float2 _zPlanes{ 0.1f, 1000.f };
        Angle::DEGREES_F _fov{ 60.f };
        U8     _playerIndex = 0u;
    };

    struct SceneDefaults
    {
        SimpleTime _timeOfDay;
        SimpleDate _sunDate;
        F32        _dayNightSpeedFactor = 1.f;
    };

    struct Stats
    {
        size_t _capturedTransforms = 0u;
        size_t _rebasedTransforms = 0u;
        size_t _restoredTransforms = 0u; // last reset
        size_t _memoryBytes = 0u;
        F32    _captureMS = 0.f;
        F32    _resetMS = 0.f;
    };

    [[nodiscard]] bool active() const noexcept;
    void reserve( size_t expectedNodeCount );
    void begin( size_t expectedNodeCount );
    /// Keeps the allocated memory for the next run
    void end() noexcept;
    void releaseMemory() noexcept;

    void captureTransform( I64 nodeGUID, const TransformValues& authored );
    void rebaseTransform( I64 nodeGUID, U32 transformPartsMask, const TransformValues& live );
    void forgetTransform( I64 nodeGUID ) noexcept;
    [[nodiscard]] const TransformValues* findTransform( I64 nodeGUID ) const noexcept;
    [[nodiscard]] size_t transformCount() const noexcept;

    [[nodiscard]] SceneDefaults& sceneDefaults() noexcept;
    [[nodiscard]] const SceneDefaults& sceneDefaults() const noexcept;
    void rebaseSceneDefault( SceneDefaultsField field, const SceneDefaults& live ) noexcept;
    using PlayerCameraList = fixed_vector<PlayerCameraDefault, Config::MAX_LOCAL_PLAYER_COUNT, false>;
    [[nodiscard]] PlayerCameraList& playerCameras() noexcept;
    [[nodiscard]] const PlayerCameraList& playerCameras() const noexcept;
    void rebasePlayerCamera( U8 playerIndex, const float3& eye, const quatf& orientation ) noexcept;

    [[nodiscard]] Stats& stats() noexcept;
    [[nodiscard]] const Stats& stats() const noexcept;

    void refreshMemoryStat() noexcept;

  private:
    static constexpr size_t EMPTY_SLOT = SIZE_MAX;

    struct LookupSlot
    {
        I64 _guid = -1;
        size_t _index = EMPTY_SLOT;
    };

    [[nodiscard]] static size_t HashGUID( I64 guid ) noexcept;
    [[nodiscard]] static size_t LookupTableSizeFor( size_t expectedCount ) noexcept;
    void rehashLookup( size_t slotCount );
    void insertLookupUnchecked( I64 guid, size_t index ) noexcept;
    void insertLookup( I64 guid, size_t index );
    [[nodiscard]] size_t findLookupSlot( I64 guid ) const noexcept;

    vector<LookupSlot> _lookup;
    vector<TransformValues> _transforms;
    vector<I64> _guids;
    PlayerCameraList _playerCameras;
    SceneDefaults _sceneDefaults;
    Stats _stats;
    bool _active = false;
};

} //namespace Divide

#endif //DVD_SIMULATION_BASELINE_H_
