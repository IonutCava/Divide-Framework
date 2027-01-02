#pragma once
// Copyright (c) 2026 DIVIDE-Studio

#include "Rendering/Camera/Headers/CameraTrack.h"

namespace Divide
{
    class Camera;
}

namespace Divide::RenderSmokeTest
{
    /// CameraAnimator owner ID of the smoke camera script playback
    constexpr U32 SMOKE_CAMERA_OWNER = 0x534D4B43u;

    enum class CameraScriptFrame : U8
    {
        /// Positions in world metres, absolute angles
        WORLD = 0,
        /// Positions as (right, up, forward) metres from the start eye along the start heading; yaw is added to the start yaw
        START
    };

    enum class CameraScriptRotation : U8
    {
        NONE = 0,
        /// The eye and orientation the camera had when the playback began
        START,
        EULER,
        SPIN,
        LOOK_AT
    };

    struct CameraScriptKey
    {
        EaseCurve _ease;
        float3 _eye;
        /// LOOK_AT target
        float3 _target;
        /// x = pitch, y = yaw, z = roll. LOOK_AT keys use only the roll.
        vec3<Angle::DEGREES_F> _euler;
        F32 _time{ 0.f };
        Angle::DEGREES_F _fov{ 60.f };
        CameraScriptRotation _rotation{ CameraScriptRotation::NONE };
        bool _hasEye{ false };
        bool _hasFoV{ false };
    };

    /// Camera keys authored for a smoke run, before the start pose is known
    struct CameraScript
    {
        vector<CameraScriptKey> _keys;
        CameraPath _path{ CameraPath::LINEAR };
        CameraScriptFrame _frame{ CameraScriptFrame::WORLD };
    };

    /// Parses a finite decimal such as "-2.5" or "1e3" (no sign "+", hex, "inf" or "nan"), independent of the C locale. Never throws.
    /// Rounding may differ from std::from_chars by one ulp. Denormal results are rejected where flush-to-zero is on, as in the engine.
    [[nodiscard]] bool ParseDecimal( std::string_view token, F32& valueOut ) noexcept;
    /// Parses a ".camtrack" file. On failure, errorOut names the line and scriptOut is left unchanged.
    [[nodiscard]] bool ParseCameraScript( std::string_view text, CameraScript& scriptOut, std::string& errorOut );
    [[nodiscard]] bool IsBuiltInCameraScript( std::string_view name ) noexcept;
    [[nodiscard]] bool BuiltInCameraScript( std::string_view name, CameraScript& scriptOut );
    /// Resolves the script against the pose the camera had when the playback began
    void BuildCameraTrack( const CameraScript& script, const CameraPose& startPose, CameraTrack& trackOut );

    /// Reads and validates the requested built-in name or .camtrack file at startup, keeping it for UpdateCameraScript
    [[nodiscard]] bool LoadCameraScript( std::string_view source, std::string& errorOut );

    /// Starts the smoke camera script playback once the scene is ready, then pins it to the per-present track time.
    /// Called every frame before CameraAnimator::Update. Does nothing unless a camera script was requested.
    /// Returns true until the first frame of the playback is presented.
    [[nodiscard]] bool UpdateCameraScript( const Camera* playerCamera );
} // namespace Divide::RenderSmokeTest
