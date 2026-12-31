/*
Copyright (c) 2018-2026 DIVIDE-Studio
Copyright (c) 2009-2026 Ionut Cava

This file is part of DIVIDE Framework.

Permission is hereby granted, free of charge, to any person obtaining a copy of
this software
and associated documentation files (the "Software"), to deal in the Software
without restriction,
including without limitation the rights to use, copy, modify, merge, publish,
distribute, sublicense,
and/or sell copies of the Software, and to permit persons to whom the Software
is furnished to do so,
subject to the following conditions:

The above copyright notice and this permission notice shall be included in all
copies or substantial portions of the Software.

THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
IMPLIED,
INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY, FITNESS FOR A
PARTICULAR PURPOSE AND NONINFRINGEMENT.
IN NO EVENT SHALL THE AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM,
DAMAGES OR OTHER LIABILITY,
WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM, OUT OF OR IN
CONNECTION WITH THE SOFTWARE
OR THE USE OR OTHER DEALINGS IN THE SOFTWARE.

*/

#pragma once
#ifndef DVD_TRANSFORM_COMPONENT_H_
#define DVD_TRANSFORM_COMPONENT_H_

#include "SGNComponent.h"
#include "TransformEdit.h"
#include "Core/Math/Headers/Transform.h"

namespace Divide 
{
class Editor;
class PhysicsAsset;
class PhysicsAPIWrapper;
class PhysicsCharacter;
class SceneScriptBindings;
class Scene;
class Gizmo;
class PropertyWindow;
class NodeCreator;

namespace Attorney {
    class TransformComponentScene;
    class TransformComponentGizmo;
    class TransformComponentPropertyWindow;
    class TransformComponentNodeCreator;
    class TransformComponentSGN;
    class TransformComponentPhysics;
    class TransformComponentScript;
    class TransformComponentEditor;
    class TransformComponentTestAccess;
}

enum class NodeUsageContext : U8;

enum class TransformType : U8 {
    NONE = 0,
    TRANSLATION = toBit(1),
    SCALE = toBit(2),
    ROTATION = toBit(3),
    ALL = TRANSLATION | SCALE | ROTATION,
    SNAP = toBit(4), //< Not a part of the pose, see TransformComponent::snap
    COUNT = 5
};
DIVIDE_ENUM_FLAGS(TransformType);

/// Copies the parts named by transformTypeMask (TransformType bits) from source to target, leaving the other parts as they are
void CopyTransformParts( TransformValues& target, const TransformValues& source, U32 transformTypeMask ) noexcept;

BEGIN_COMPONENT_EXT1(Transform, ComponentType::TRANSFORM, ITransform)
    friend class Attorney::TransformComponentEditor;
    friend class Attorney::TransformComponentSGN;
    friend class Attorney::TransformComponentPhysics;
    friend class Attorney::TransformComponentScript;
    friend class Attorney::TransformComponentScene;
    friend class Attorney::TransformComponentGizmo;
    friend class Attorney::TransformComponentPropertyWindow;
    friend class Attorney::TransformComponentNodeCreator;

    public:
        enum class ScalingMode : U8
        {
            UNIFORM = 0u,
            NON_UNIFORM
        };

        enum class RotationMode: U8
        {
            LOCAL,
            RELATIVE_TO_PARENT
        };

        struct Values
        {

            mat4<F32> _matrix{ MAT4_IDENTITY };
            TransformValues _previousValues;
            TransformValues _values;
            U32 _snapCount = 0u; //< Changes whenever the pose jumped instead of moving
            bool _computed = false;
            bool _historyInitialized = false;
            bool _historyNeedsAdvance = false;
        };

    public:
     TransformComponent(SceneGraphNode* parentSGN, PlatformContext& context);

     void reset();

                   void             getWorldMatrix(mat4<F32>& matOut) const;
     [[nodiscard]] const mat4<F32>& getWorldMatrix() const;

     /// Component <-> Transform interface
     void setPosition(const float3& position) override;
     void setPosition(F32 x, F32 y, F32 z) override;
     void setPositionX(F32 positionX) override;
     void setPositionY(F32 positionY) override;
     void setPositionZ(F32 positionZ) override;
     void translate(const float3& axisFactors) override;
     using ITransform::setPosition;

     void setScale(F32 amount) override;
     /// Unequal axes switch the component to ScalingMode::NON_UNIFORM
     void setScale(const float3& amount) override;
     /// Unequal axes switch the component to ScalingMode::NON_UNIFORM
     void setScale(F32 X, F32 Y, F32 Z) override;
     void setScaleX(F32 amount) override;
     void setScaleY(F32 amount) override;
     void setScaleZ(F32 amount) override;
     void scale(const float3& axisFactors) override;
     void scaleX(F32 amount) override;
     void scaleY(F32 amount) override;
     void scaleZ(F32 amount) override;
     using ITransform::setScale;

     void setRotation(const float3& axis, Angle::DEGREES_F degrees) override;
     void setRotation(Angle::DEGREES_F pitch, Angle::DEGREES_F yaw, Angle::DEGREES_F roll) override;
     void setRotation(const quatf& quat) override;
     void setRotationX(Angle::DEGREES_F angle) override;
     void setRotationY(Angle::DEGREES_F angle) override;
     void setRotationZ(Angle::DEGREES_F angle) override;
     using ITransform::setRotation;

     void rotate(const float3& axis, Angle::DEGREES_F degrees) override;
     void rotate(Angle::DEGREES_F pitch, Angle::DEGREES_F yaw, Angle::DEGREES_F roll) override;
     void rotate(const quatf& quat) override;
     void rotateSlerp(const quatf& quat, D64 deltaTime) override;
     void rotateX(Angle::DEGREES_F angle) override;
     void rotateY(Angle::DEGREES_F angle) override;
     void rotateZ(Angle::DEGREES_F angle) override;
     using ITransform::rotate;

     [[nodiscard]] const float3 getLocalDirection(const float3& worldForward = WORLD_Z_NEG_AXIS) const;
     [[nodiscard]] const float3 getWorldDirection(const float3& worldForward = WORLD_Z_NEG_AXIS) const;

     /// Sets a new, local only, direction for the current component based on the specified world forward direction
     void setDirection(const float3& fwdDirection, const float3& upDirection = WORLD_Y_AXIS);
     void setTransform(const TransformValues& values);

     [[nodiscard]] const float3& getWorldPosition() const;
     [[nodiscard]] const float3& getLocalPosition() const;

     [[nodiscard]] float3 getFwdVector() const;
     [[nodiscard]] float3 getUpVector() const;
     [[nodiscard]] float3 getRightVector() const;

     [[nodiscard]] const float3& getWorldScale() const;
     [[nodiscard]] const float3& getLocalScale() const;

     [[nodiscard]] const quatf& getWorldOrientation() const;
     [[nodiscard]] const quatf& getLocalOrientation() const;

     void setTransforms(const mat4<F32>& transform);

     /// Draws this node and everything below it at the pose of the next transform update, without a blend from the last
     /// one. Call it after the setters that move the node.
     void snap() noexcept;

     [[nodiscard]] TransformValues getLocalValues() const;
     [[nodiscard]] TransformValues getInterpolatedWorldValues( F32 factor ) const; ///< 0: previous tick, 1: current tick

     void pushTransforms();
     bool popTransforms();

     [[nodiscard]] bool saveCache(ByteBuffer& outputBuffer) const override;
     [[nodiscard]] bool loadCache(ByteBuffer& inputBuffer) override;


     PROPERTY_RW(bool, editorLockPosition, false);
     PROPERTY_RW(bool, editorLockRotation, false);
     PROPERTY_RW(bool, editorLockScale, false);

     PROPERTY_RW(ScalingMode, scalingMode, ScalingMode::UNIFORM);
     PROPERTY_RW(RotationMode, rotationMode, RotationMode::RELATIVE_TO_PARENT);

     PROPERTY_R_IW(Values, local);
     PROPERTY_R_IW(Values, world);

  protected:
     friend class TransformSystem;
     template<typename T, typename U>
     friend class ECSSystem;
     friend class Attorney::TransformComponentTestAccess;


     void setTransformDirty(TransformType type) noexcept;
     void setTransformDirty(U32 typeMask) noexcept;

     void onParentUsageChanged(NodeUsageContext context) noexcept;

     [[nodiscard]] TransformValues pendingLocalValues() const;
     [[nodiscard]] TransformValues pendingWorldValues() const;
     [[nodiscard]] bool prepareParentChange(const SceneGraphNode* oldParent,
                                            const SceneGraphNode* newParent,
                                            TransformValues& localOut) const;

     void getScale(float3& scaleOut) const override;
     void getPosition(float3& posOut) const override;
     void getOrientation(quatf& quatOut) const override;

     //Derived = World
     [[nodiscard]] quatf  getDerivedOrientation() const;
     [[nodiscard]] float3 getDerivedPosition()    const;
     [[nodiscard]] float3 getDerivedScale()       const;


  private:
    // Callers usually nest one level deep (WarScene can reach two when a dropped flag is recaptured).
    // Every scene node pays for each inline slot, so deeper pushes overflow to the heap instead.
    static constexpr size_t TRANSFORM_STACK_INLINE_DEPTH = 1u;
    using TransformStack = std::stack<TransformValues, fixed_vector<TransformValues, TRANSFORM_STACK_INLINE_DEPTH, true>>;

    std::atomic_uint _transformUpdatedMask{};
    TransformStack   _transformStack{};
    Transform        _transformInterface;
    TransformEdit    _edit{};

    NodeUsageContext _parentUsageContext;

    U64 _worldResolutionEpoch = 0u;
    U32 _broadcastMask = 0u;
    bool _uniformScaled = true;

    mutable SharedMutex _lock{};


END_COMPONENT(Transform);

namespace Attorney
{
    class TransformComponentEditor
    {
        [[nodiscard]] static TransformValues pendingLocalValues(const TransformComponent& comp)
        {
            return comp.pendingLocalValues();
        }
        static void onEdited(TransformComponent& comp, const TransformValues& values, const U32 partsMask)
        {
            comp._edit.onEdited(values, partsMask);
        }
        /// The values are the exact numbers in the scene file
        static void onFileRead(TransformComponent& comp, const float3& position, const vec3<Angle::DEGREES_F>& orientation, const float3& scale) noexcept
        {
            comp._edit.onFileRead(TransformEdit::FileID(position, orientation, scale));
        }
        static void onFileWriteStart(TransformComponent& comp, const TransformValues& values, const vec3<Angle::DEGREES_F>& orientation) noexcept
        {
            comp._edit.onFileWriteStart(TransformEdit::FileID(values._translation, orientation, values._scale), values);
        }
        friend class Divide::Editor;
        friend class Divide::EditorComponent;
    };

    class TransformComponentSGN
    {
        static void onParentUsageChanged(TransformComponent& comp, const NodeUsageContext context) noexcept
        {
            comp.onParentUsageChanged(context);
        }
        /// The transform that was last collected for the scene file
        [[nodiscard]] static U64 pendingFileID(const TransformComponent& comp) noexcept
        {
            return comp._edit.pendingFileID();
        }
        [[nodiscard]] static bool edited(const TransformComponent& comp) noexcept
        {
            return comp._edit.edited();
        }
        
        [[nodiscard]] static bool prepareParentChange(const TransformComponent& comp, const SceneGraphNode* oldParent,
                                                      const SceneGraphNode* newParent, TransformValues& localOut)
        {
            return comp.prepareParentChange(oldParent, newParent, localOut);
        }
        friend class Divide::SceneGraphNode;
    };

    class TransformComponentPhysics
    {
        /// Bodies are created and switched at frame start, before TransformSystem resolves this frame's world values
        [[nodiscard]] static TransformValues pendingWorldValues(const TransformComponent& comp)
        {
            return comp.pendingWorldValues();
        }
        [[nodiscard]] static TransformValues pendingLocalValues(const TransformComponent& comp)
        {
            return comp.pendingLocalValues();
        }
        friend class Divide::PhysicsAsset;
        friend class Divide::PhysicsAPIWrapper;
        friend class Divide::PhysicsCharacter;
    };

    class TransformComponentScript
    {
        /// Scripts read back values they set earlier in the same frame, before TransformSystem applies them
        [[nodiscard]] static TransformValues pendingLocalValues(const TransformComponent& comp)
        {
            return comp.pendingLocalValues();
        }
        friend class Divide::SceneScriptBindings;
    };

    class TransformComponentScene
    {
        [[nodiscard]] static TransformValues PendingLocalValues( const TransformComponent& comp )
        {
            return comp.pendingLocalValues();
        }
        [[nodiscard]] static const TransformValues* EditedValues( const TransformComponent& comp ) noexcept
        {
            return comp._edit.editedValues();
        }
        static void OnEdited( TransformComponent& compInOut, const TransformValues& values )
        {
            compInOut._edit.onEdited( values, to_U32( TransformType::ALL ) );
        }
        friend class Divide::Scene;
    };

    class TransformComponentGizmo
    {
        [[nodiscard]] static TransformValues PendingLocalValues( const TransformComponent& comp )
        {
            return comp.pendingLocalValues();
        }
        friend class Divide::Gizmo;
    };

    class TransformComponentPropertyWindow
    {
        [[nodiscard]] static TransformValues PendingLocalValues( const TransformComponent& comp )
        {
            return comp.pendingLocalValues();
        }
        friend class Divide::PropertyWindow;
    };

    class TransformComponentNodeCreator
    {
        [[nodiscard]] static TransformValues PendingLocalValues( const TransformComponent& comp )
        {
            return comp.pendingLocalValues();
        }
        friend class Divide::NodeCreator;
    };

} //namespace Attorney

} //namespace Divide

#endif //DVD_TRANSFORM_COMPONENT_H_
