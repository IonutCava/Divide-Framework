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

#pragma once
#ifndef DVD_TRANSFORM_INTERFACE_H_
#define DVD_TRANSFORM_INTERFACE_H_

namespace Divide
{

struct TransformValues
{
    /// All orientation/rotation info is stored in a Quaternion
    quatf _orientation{};
    float3 _translation{ VECTOR3_ZERO };
    /// Scaling is stored as a 3 component vector.
    /// This helps us check more easily if it's an uniform scale or not
    float3 _scale{ VECTOR3_UNIT };
};

[[nodiscard]] TransformValues Lerp(const TransformValues& a, const TransformValues& b, F32 t);
[[nodiscard]] mat4<F32> GetMatrix(const TransformValues& values);

[[nodiscard]] TransformValues ApplyTransform(const TransformValues& src, const TransformValues& transform);

bool operator==(const TransformValues& lhs, const TransformValues& rhs);
bool operator!=(const TransformValues& lhs, const TransformValues& rhs);


class ITransform
{
public:
	virtual ~ITransform() = default;
    virtual void setPosition(const float3& position) = 0;
    virtual void setPosition(F32 x, F32 y, F32 z) = 0;
    virtual void setPositionX(F32 positionX) = 0;
    virtual void setPositionY(F32 positionY) = 0;
    virtual void setPositionZ(F32 positionZ) = 0;
    /// Add the specified translation factors to the current local position
    virtual void translate(const float3& axisFactors) = 0;

    /// Set the local X,Y and Z scale to the same factor
    virtual void setScale(F32 amount) = 0;
    virtual void setScale(const float3& amount) = 0;
    virtual void setScale(F32 X, F32 Y, F32 Z) = 0;
    virtual void setScaleX(F32 amount) = 0;
    virtual void setScaleY(F32 amount) = 0;
    virtual void setScaleZ(F32 amount) = 0;
    /// Multiply the local scale by the specified factors
    virtual void scale(const float3& axisFactors) = 0;
    /// Increase the scaling factor on the X axis by the specified factor
    virtual void scaleX(F32 amount) = 0;
    /// Increase the scaling factor on the Y axis by the specified factor
    virtual void scaleY(F32 amount) = 0;
    /// Increase the scaling factor on the Z axis by the specified factor
    virtual void scaleZ(F32 amount) = 0;

    /// Set the local orientation using the Axis-Angle system.
    virtual void setRotation(const float3& axis, Angle::DEGREES_F degrees) = 0;
    /// Set the local orientation using the Euler system.
    virtual void setRotation(Angle::DEGREES_F pitch, Angle::DEGREES_F yaw, Angle::DEGREES_F roll) = 0;
    /// Set the local orientation so that it matches the specified quaternion.
    virtual void setRotation(const quatf& quat) = 0;
    /// Set the rotation on the X axis (Axis-Angle used) by the specified angle
    virtual void setRotationX(Angle::DEGREES_F angle) = 0;
    /// Set the rotation on the Y axis (Axis-Angle used) by the specified angle
    virtual void setRotationY(Angle::DEGREES_F angle) = 0;
    /// Set the rotation on the Z axis (Axis-Angle used) by the specified angle
    virtual void setRotationZ(Angle::DEGREES_F angle) = 0;
    /// Apply the specified Axis-Angle rotation starting from the current orientation.
    virtual void rotate(const float3& axis, Angle::DEGREES_F degrees) = 0;
    /// Apply the specified Euler rotation starting from the current orientation.
    virtual void rotate(Angle::DEGREES_F pitch, Angle::DEGREES_F yaw, Angle::DEGREES_F roll) = 0;
    /// Apply the specified Quaternion rotation starting from the current orientation.
    virtual void rotate(const quatf& quat) = 0;
    /// Perform a SLERP rotation towards the specified quaternion
    virtual void rotateSlerp(const quatf& quat, D64 deltaTime) = 0;
    /// Rotate on the X axis (Axis-Angle used) by the specified angle
    virtual void rotateX(Angle::DEGREES_F angle) = 0;
    /// Rotate on the Y axis (Axis-Angle used) by the specified angle
    virtual void rotateY(Angle::DEGREES_F angle) = 0;
    /// Rotate on the Z axis (Axis-Angle used) by the specified angle
    virtual void rotateZ(Angle::DEGREES_F angle) = 0;
    /// Set the euler rotation in degrees
    void setRotationEuler( const vec3<Angle::DEGREES_F>& euler );
    void translate( F32 x, F32 y, F32 z );
    void translateX( F32 positionX);
    void translateY( F32 positionY);
    void translateZ( F32 positionZ);
    /// Increase the scaling factor on all three axis by an uniform factor
    void scale( F32 amount);
    /// Increase the scaling factor on all three axis by the specified amounts
    void scale( F32 x, F32 y, F32 z);
    void rotate( F32 xAxis, F32 yAxis, F32 zAxis, Angle::DEGREES_F degrees);
    void rotate( const vec3<Angle::DEGREES_F>& euler);
    
    virtual void getScale(float3& scaleOut) const = 0;
    virtual void getPosition(float3& posOut) const = 0;
    virtual void getOrientation(quatf& quatOut) const = 0;
};

}
#endif //DVD_TRANSFORM_INTERFACE_H_

#include "TransformInterface.inl"
