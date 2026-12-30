#pragma once
// Copyright (c) 2026 DIVIDE-Studio

#include "Core/Math/Headers/Easing.h"
#include "Rendering/PostFX/Headers/DepthOfFieldBlur.h"

namespace Divide
{
    enum class CameraTrackChannel : U8
    {
        NONE           = 0u,
        EYE            = 1u << 0u,
        ROTATION       = 1u << 1u,
        FOV            = 1u << 2u,
        CLIP_PLANES    = 1u << 3u,
        DEPTH_OF_FIELD = 1u << 4u,
        ALL            = (1u << 5u) - 1u
    };

    DIVIDE_ENUM_FLAGS( CameraTrackChannel );

    [[nodiscard]] constexpr bool HasChannel( const CameraTrackChannel mask, const CameraTrackChannel channel ) noexcept
    {
        return (mask & channel) != CameraTrackChannel::NONE;
    }

    enum class CameraPath : U8
    {
        LINEAR = 0,
        CATMULL_ROM,
        COUNT
    };

    namespace Names
    {
        static const char* cameraPath[] = {
            "LINEAR", "CATMULL_ROM", "NONE"
        };
    }

    static_assert(std::size( Names::cameraPath ) == to_base( CameraPath::COUNT ) + 1, "CameraPath name array out of sync!");

    namespace TypeUtil
    {
        [[nodiscard]] const char* CameraPathToString( CameraPath path ) noexcept;
        [[nodiscard]] CameraPath StringToCameraPath( std::string_view name ) noexcept;
    }

    enum class CameraRotationKeyType : U8
    {
        EULER = 0,
        LOOK_AT_POINT,
        LOOK_AT_NODE,
        COUNT
    };

    /// People author camera rotations as yaw/pitch/roll in degrees: the camera turns by yaw about world up (positive turns right,
    /// towards +X), then tilts by pitch about its right axis (positive looks down) and banks by roll about its view axis.
    /// The signs match Camera::setRotation, and so do the results whenever only one of the three angles is set. With several
    /// angles set, Camera::setRotation applies yaw after pitch, so it doesn't give a heading and an elevation.
    [[nodiscard]] quatf CameraOrientation( Angle::DEGREES_F yaw, Angle::DEGREES_F pitch, Angle::DEGREES_F roll ) noexcept;
    /// euler.x = pitch, euler.y = yaw, euler.z = roll, as in Camera::euler()
    [[nodiscard]] quatf CameraOrientation( const vec3<Angle::DEGREES_F>& euler ) noexcept;
    /// Inverse of CameraOrientation, with yaw and roll in [-180, 180] and pitch in [-90, 90].
    /// When looking straight up or down, roll is folded into yaw.
    [[nodiscard]] vec3<Angle::DEGREES_F> CameraEuler( const quatf& orientation ) noexcept;

    struct CameraPose
    {
        quatf _orientation;
        float3 _eye;
        float2 _zPlanes{ 0.1f, 1000.f };
        /// x = focal depth in metres, y = aperture as an f-number
        float2 _depthOfField{ 10.f, 2.8f };
        Angle::DEGREES_F _fov{ 60.f };
    };

    template<typename T>
    struct CameraKey
    {
        /// Shapes the move from the previous key into this one
        EaseCurve _ease;
        T _value;
        F32 _time{ 0.f };
    };

    struct CameraRotationKey
    {
        /// EULER keys only
        quatf _orientation;
        /// Shapes the move from the previous key into this one
        EaseCurve _ease;
        /// Authored angles of EULER keys (x = pitch, y = yaw, z = roll). Look-at keys only use the roll.
        vec3<Angle::DEGREES_F> _euler;
        /// LOOK_AT_POINT target, or the fallback target of a LOOK_AT_NODE key while its node can't be resolved
        float3 _target;
        F32 _time{ 0.f };
        U16 _targetSlot{ 0u };
        CameraRotationKeyType _type{ CameraRotationKeyType::EULER };
        /// Interpolate the authored angles from the previous key instead of taking the shortest arc, so yaw 0 to 720 turns twice
        bool _spin{ false };
    };

    /// Independent channels of keyframes, each sorted by time in seconds. Keys that share a time form a cut.
    class CameraTrack
    {
      public:
        static constexpr F32 MAX_KEY_TIME = 24.f * 60.f * 60.f;

        /// Adds an eye, a rotation and a FoV key at the same time
        void addKey( F32 time, const float3& eye, const vec3<Angle::DEGREES_F>& euler, Angle::DEGREES_F verticalFoV, const EaseCurve& ease = {} );
        void addEyeKey( F32 time, const float3& eye, const EaseCurve& ease = {} );
        void addRotationKey( F32 time, const vec3<Angle::DEGREES_F>& euler, const EaseCurve& ease = {} );
        void addSpinKey( F32 time, const vec3<Angle::DEGREES_F>& euler, const EaseCurve& ease = {} );
        void addLookAtKey( F32 time, const float3& target, Angle::DEGREES_F roll = 0.f, const EaseCurve& ease = {} );
        void addLookAtNodeKey( F32 time, I64 nodeGUID, const float3& fallbackTarget, Angle::DEGREES_F roll = 0.f, const EaseCurve& ease = {} );
        void addFoVKey( F32 time, Angle::DEGREES_F verticalFoV, const EaseCurve& ease = {} );
        void addClipPlanesKey( F32 time, float2 zPlanes, const EaseCurve& ease = {} );
        void addDepthOfFieldKey( F32 time, F32 focalDepth, F32 aperture, const EaseCurve& ease = {} );
        void clear() noexcept;

        /// Writes every channel that has keys into poseInOut; other channels keep their values.
        /// Look-at keys aim from the evaluated eye. LOOK_AT_NODE keys aim at nodeTargets[slot], or at their fallback target
        /// when nodeTargets doesn't cover the slot. Values are clamped to ranges the camera and PostFX accept.
        void evaluate( F32 time, std::span<const float3> nodeTargets, CameraPose& poseInOut ) const noexcept;

        [[nodiscard]] F32 duration() const noexcept;
        [[nodiscard]] CameraTrackChannel channels() const noexcept;
        [[nodiscard]] bool empty() const noexcept;

        [[nodiscard]] std::span<const CameraKey<float3>> eyeKeys() const noexcept;
        [[nodiscard]] std::span<const CameraRotationKey> rotationKeys() const noexcept;
        [[nodiscard]] std::span<const CameraKey<Angle::DEGREES_F>> fovKeys() const noexcept;
        [[nodiscard]] std::span<const CameraKey<float2>> clipPlaneKeys() const noexcept;
        [[nodiscard]] std::span<const CameraKey<float2>> depthOfFieldKeys() const noexcept;
        /// GUIDs of the nodes that LOOK_AT_NODE keys aim at, indexed by CameraRotationKey::_targetSlot
        [[nodiscard]] std::span<const I64> targetNodes() const noexcept;

        PROPERTY_RW( CameraPath, eyePath, CameraPath::LINEAR );
        /// The look of the depth of field keys. Unset keeps the shared look.
        PROPERTY_RW( std::optional<DepthOfFieldBlur>, depthOfFieldBlur );

      private:
        void addRotationKeyInternal( CameraRotationKey&& key );

      private:
        vector<CameraKey<float3>> _eyeKeys;
        vector<CameraRotationKey> _rotationKeys;
        vector<CameraKey<Angle::DEGREES_F>> _fovKeys;
        vector<CameraKey<float2>> _clipPlaneKeys;
        vector<CameraKey<float2>> _depthOfFieldKeys;
        vector<I64> _targetNodes;
        F32 _duration{ 0.f };
    };

    TYPEDEF_SMART_POINTERS_FOR_TYPE( CameraTrack );

} //namespace Divide
