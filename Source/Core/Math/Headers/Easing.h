#pragma once
// Copyright (c) 2026 DIVIDE-Studio

namespace Divide
{
    /// The IN_* to IN_OUT_BOUNCE curves mirror the easing macros in Assets/Shaders/GLSL/Common/utility.cmn.
    enum class EaseType : U8
    {
        LINEAR = 0,
        SMOOTH_STEP,
        IN_SINE,
        OUT_SINE,
        IN_OUT_SINE,
        IN_QUAD,
        OUT_QUAD,
        IN_OUT_QUAD,
        IN_CUBIC,
        OUT_CUBIC,
        IN_OUT_CUBIC,
        IN_QUART,
        OUT_QUART,
        IN_OUT_QUART,
        IN_QUINT,
        OUT_QUINT,
        IN_OUT_QUINT,
        IN_EXPO,
        OUT_EXPO,
        IN_OUT_EXPO,
        IN_CIRC,
        OUT_CIRC,
        IN_OUT_CIRC,
        IN_BACK,
        OUT_BACK,
        IN_OUT_BACK,
        IN_ELASTIC,
        OUT_ELASTIC,
        IN_OUT_ELASTIC,
        IN_BOUNCE,
        OUT_BOUNCE,
        IN_OUT_BOUNCE,
        CUBIC_BEZIER,
        COUNT
    };

    namespace Names
    {
        static const char* easeType[] = {
            "LINEAR", "SMOOTH_STEP",
            "IN_SINE", "OUT_SINE", "IN_OUT_SINE",
            "IN_QUAD", "OUT_QUAD", "IN_OUT_QUAD",
            "IN_CUBIC", "OUT_CUBIC", "IN_OUT_CUBIC",
            "IN_QUART", "OUT_QUART", "IN_OUT_QUART",
            "IN_QUINT", "OUT_QUINT", "IN_OUT_QUINT",
            "IN_EXPO", "OUT_EXPO", "IN_OUT_EXPO",
            "IN_CIRC", "OUT_CIRC", "IN_OUT_CIRC",
            "IN_BACK", "OUT_BACK", "IN_OUT_BACK",
            "IN_ELASTIC", "OUT_ELASTIC", "IN_OUT_ELASTIC",
            "IN_BOUNCE", "OUT_BOUNCE", "IN_OUT_BOUNCE",
            "CUBIC_BEZIER", "NONE"
        };
    }

    static_assert(std::size( Names::easeType ) == to_base( EaseType::COUNT ) + 1, "EaseType name array out of sync!");

    namespace TypeUtil
    {
        [[nodiscard]] const char* EaseTypeToString( EaseType type ) noexcept;
        [[nodiscard]] EaseType StringToEaseType( std::string_view name ) noexcept;
    }

    struct EaseCurve
    {
        /// CUBIC_BEZIER control points, as in CSS cubic-bezier( x1, y1, x2, y2 ). The default matches CSS "ease".
        float2 _controlPoint1{ 0.25f, 0.1f };
        float2 _controlPoint2{ 0.25f, 1.f };
        EaseType _type{ EaseType::LINEAR };

        bool operator==( const EaseCurve& other ) const = default;
    };

    /// Maps t (clamped to [0, 1]) to eased progress. BACK and ELASTIC curves overshoot [0, 1] between the end points.
    [[nodiscard]] F32 Ease( EaseType type, F32 t ) noexcept;
    [[nodiscard]] F32 Ease( const EaseCurve& curve, F32 t ) noexcept;
    /// x1 and x2 are clamped to [0, 1] so that the curve stays a function of t.
    [[nodiscard]] F32 CubicBezierEase( float2 controlPoint1, float2 controlPoint2, F32 t ) noexcept;

    /// Centripetal Catmull-Rom (alpha = 0.5) segment between p1 (t = 0) and p2 (t = 1).
    /// It never forms cusps or self-intersections between unevenly spaced points.
    [[nodiscard]] float3 CatmullRom( const float3& p0, const float3& p1, const float3& p2, const float3& p3, F32 t ) noexcept;

} //namespace Divide
