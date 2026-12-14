/*
Copyright (c) 2018 DIVIDE-Studio
Copyright (c) 2009 Ionut Cava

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

#ifndef DVD_TRANSFORM_INL_
#define DVD_TRANSFORM_INL_

namespace Divide {

inline void Transform::setPosition(const float3& position) noexcept
{
    setPosition(position.x, position.y, position.z);
}

inline void Transform::setPosition(const F32 x, const F32 y, const F32 z) noexcept
{
    _translation.set(x, y, z);
}

inline void Transform::setPositionX(const F32 positionX) noexcept
{
    setPosition(positionX, _translation.y, _translation.z);
}
inline void Transform::setPositionY(const F32 positionY) noexcept
{
    setPosition(_translation.x, positionY, _translation.z);
}

inline void Transform::setPositionZ(const F32 positionZ) noexcept
{
    setPosition(_translation.x, _translation.y,  positionZ);
}

inline void Transform::setScale(const F32 amount) noexcept
{
    _scale.set(amount);
}

inline void Transform::setScale(const float3& amount) noexcept
{
    _scale.set(amount);
}

inline void Transform::setScale(F32 X, F32 Y, F32 Z) noexcept
{
    _scale.set(X, Y, Z);
}

inline void Transform::setRotation(const float3& axis, const Angle::DEGREES_F degrees) noexcept
{
    _orientation.fromAxisAngle(axis, Angle::to_RADIANS(degrees));
    _orientation.normalize();
}

inline void Transform::setRotation(const Angle::DEGREES_F pitch, const Angle::DEGREES_F yaw, const Angle::DEGREES_F roll) noexcept
{
    _orientation.fromEuler(Angle::to_RADIANS(pitch), Angle::to_RADIANS(yaw), Angle::to_RADIANS(roll));
}

inline void Transform::setRotation(const quatf& quat) noexcept
{
    _orientation.set(quat);
    _orientation.normalize();
}

inline void Transform::translate(const float3& axisFactors) noexcept
{
    _translation += axisFactors;
}

inline void Transform::scale(const float3& axisFactors) noexcept
{
    _scale *= axisFactors;
}

/// Apply the specified Axis-Angle rotation starting from the current orientation.
inline void Transform::rotate(const float3& axis, const Angle::DEGREES_F degrees) noexcept
{
    rotate(quatf(axis, Angle::to_RADIANS(degrees)));
}

/// Apply the specified Euler rotation starting from the current orientation.
inline void Transform::rotate(const Angle::DEGREES_F pitch, const Angle::DEGREES_F yaw, const Angle::DEGREES_F roll) noexcept
{
    rotate(quatf(Angle::to_RADIANS(pitch), Angle::to_RADIANS(yaw), Angle::to_RADIANS(roll)));
}

/// Apply the specified Quaternion rotation starting from the current orientation.
inline void Transform::rotate(const quatf& quat) noexcept
{
    setRotation(quat * _orientation);
}

inline void Transform::rotateSlerp(const quatf& quat, const D64 deltaTime)
{
    _orientation.slerp(quat, to_F32(deltaTime));
    _orientation.normalize();
}

inline void Transform::setScaleX(const F32 amount) noexcept
{
    setScale(float3(amount, _scale.y, _scale.z));
}
inline void Transform::setScaleY(const F32 amount) noexcept {
    setScale(float3(_scale.x, amount, _scale.z));
}
inline void Transform::setScaleZ(const F32 amount) noexcept
{
    setScale(float3(_scale.x, _scale.y, amount));
}

inline void Transform::scaleX(const F32 amount) noexcept
{
    scale(float3(amount,  _scale.y, _scale.z));
}
inline void Transform::scaleY(const F32 amount) noexcept
{
    scale(float3(_scale.x, amount, _scale.z));
}
inline void Transform::scaleZ(const F32 amount) noexcept
{
    scale(float3(_scale.x, _scale.y, amount));
}
inline void Transform::rotateX(const Angle::DEGREES_F angle) noexcept
{
    rotate(float3(1, 0, 0), angle);
}
inline void Transform::rotateY(const Angle::DEGREES_F angle) noexcept
{
    rotate(float3(0, 1, 0), angle);
}
inline void Transform::rotateZ(const Angle::DEGREES_F angle) noexcept
{
    rotate(float3(0, 0, 1), angle);
}
inline void Transform::setRotationX(const Angle::DEGREES_F angle) noexcept
{
    setRotation(float3(1, 0, 0), angle);
}
inline void Transform::setRotationY(const Angle::DEGREES_F angle) noexcept
{
    setRotation(float3(0, 1, 0), angle);
}
inline void Transform::setRotationZ(const Angle::DEGREES_F angle) noexcept
{
    setRotation(float3(0, 0, 1), angle);
}

inline void Transform::getScale(float3& scaleOut) const noexcept
{
    scaleOut.set(_scale);
}

inline void Transform::getPosition(float3& posOut) const noexcept
{
    posOut.set(_translation);
}

inline void Transform::getOrientation(quatf& quatOut) const noexcept
{
    quatOut.set(_orientation);
}

inline void Transform::clone(const Transform* const transform) noexcept
{
    setValues(*transform);
}

inline void Transform::setValues(const TransformValues& values) noexcept
{
    _translation = values._translation;
    _scale = values._scale;
    _orientation = values._orientation;
}

FORCE_INLINE bool Transform::operator==(const Transform& other) const
{
    return static_cast<const TransformValues&>(*this) == static_cast<const TransformValues&>(other);
}

FORCE_INLINE bool Transform::operator!=(const Transform& other) const
{
    return static_cast<const TransformValues&>(*this) != static_cast<const TransformValues&>(other);
}
}

#endif //DVD_TRANSFORM_INL_ 
