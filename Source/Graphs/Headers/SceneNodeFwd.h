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
#ifndef DVD_SCENE_NODE_FWD_H_
#define DVD_SCENE_NODE_FWD_H_

#include "Core/Math/Headers/Ray.h"

namespace Divide {

    /// Who draws a node's own reflection and refraction views
    enum class NodeViews : U8
    {
        NONE = 0,
        DEFAULT, ///< The default pass, for a material that reflects
        CUSTOM   ///< Its callbacks. They have no fallback without a render target, so they come first
    };

    /// Usage context affects lighting, navigation, physics, etc
    enum class NodeUsageContext : U8
    {
        NODE_DYNAMIC = 0,
        NODE_STATIC
    };

    /// ToDo: Move particle emitter to components (it will make them way more dynamic) - Ionut
    enum class SceneNodeType : U16
    {
        TYPE_SPHERE_3D = 0,
        TYPE_BOX_3D,
        TYPE_QUAD_3D,
        TYPE_MESH,
        TYPE_SUBMESH,
        TYPE_TERRAIN,
        TYPE_TRANSFORM,
        TYPE_WATER,
        TYPE_PARTICLE_EMITTER,
        TYPE_SKY,
        TYPE_INFINITEPLANE,
        TYPE_VEGETATION,
        COUNT
    };

    namespace Names
    {
        extern const char* sceneNodeType[to_base(SceneNodeType::COUNT) + 1u];
    };

    FWD_DECLARE_MANAGED_CLASS(SceneNode);

    struct SGNRayResult
    {
        I64 sgnGUID = -1;
        F32 dist = F32_MAX;
        bool inside = false;
        /// The hit came from a collision shape rather than a bounds fallback; only collision shapes occlude picks
        bool collider = false;
        const char* name = nullptr;
        /// For a hit on a posed hit volume: its tag from the model's import settings, or 0 if it has none
        U64 hitTag = 0u;
        /// For a hit on a posed hit volume: its joint in the character's Animation::Skeleton
        U16 joint = U16_MAX;
    };

    struct SGNIntersectionParams
    {
        Ray _ray;
        float2 _range = { 0.f, 1.f };
        const SceneNodeType* _ignoredTypes = nullptr;
        size_t _ignoredTypesCount = 0;
        bool _includeTransformNodes = true;
    };

    [[nodiscard]] FORCE_INLINE constexpr bool IsPrimitive( const SceneNodeType type ) noexcept
    {
        return type == SceneNodeType::TYPE_BOX_3D ||
               type == SceneNodeType::TYPE_QUAD_3D ||
               type == SceneNodeType::TYPE_SPHERE_3D;
    }

    [[nodiscard]] FORCE_INLINE constexpr bool IsMesh( const SceneNodeType type ) noexcept
    {
        return type == SceneNodeType::TYPE_MESH ||
               type == SceneNodeType::TYPE_SUBMESH;
    }

    enum class NodeLoadResult : U8
    {
        FAILED = 0,
        COMPONENTS_ONLY, ///< The file belongs to another type of node or another model
        COMPLETE
    };

    [[nodiscard]] FORCE_INLINE constexpr bool Is3DObject( const SceneNodeType type ) noexcept
    {
        return IsPrimitive(type) ||
               IsMesh(type) ||
               type == SceneNodeType::TYPE_TERRAIN;
    }

    [[nodiscard]] FORCE_INLINE constexpr bool IsTransformNode( const SceneNodeType nodeType ) noexcept
    {
        return nodeType == SceneNodeType::TYPE_TRANSFORM || nodeType == SceneNodeType::TYPE_MESH;
    }

    /// The editor's node preview draws one node in isolation, so only self-contained renderables qualify.
    /// Terrain, sky, vegetation, water and the like need scene-wide state that a lone preview cannot provide.
    [[nodiscard]] constexpr bool IsNodePreviewSupported( const SceneNodeType type ) noexcept
    {
        return IsPrimitive( type ) || IsMesh( type ) || type == SceneNodeType::TYPE_PARTICLE_EMITTER;
    }

    [[nodiscard]] constexpr bool IsShadowCaster( const SceneNodeType type, const bool castsShadows ) noexcept
    {
        return castsShadows &&
               (IsPrimitive(type) || type == SceneNodeType::TYPE_SUBMESH ||
                type == SceneNodeType::TYPE_TERRAIN || type == SceneNodeType::TYPE_VEGETATION ||
                type == SceneNodeType::TYPE_PARTICLE_EMITTER);
    }

    /// World AO is a depth-only target, so it takes only node types whose materials have a depth-only shadow shader.
    /// A per-node override cannot add the others.
    [[nodiscard]] constexpr bool DrawsInWorldAO( const SceneNodeType type ) noexcept
    {
        return IsPrimitive(type) || type == SceneNodeType::TYPE_SUBMESH || type == SceneNodeType::TYPE_TERRAIN;
    }

    template<typename T>
    constexpr SceneNodeType GetSceneNodeType() { return SceneNodeType::COUNT; }

    #define DEFINE_NODE_TYPE_OVERLOAD(Name, Enum) \
    class Name; \
    template<> \
    constexpr SceneNodeType GetSceneNodeType<Name>() { return Enum; } \

    #define DEFINE_NODE_TYPE_INHERIT(Name, Enum, Base) \

    #define DEFINE_NODE_TYPE(Name, Enum) \
    DEFINE_NODE_TYPE_OVERLOAD(Name, Enum) \
    class Name final : public SceneNode

    #define DEFINE_NODE_BASE_TYPE(Name, Enum) \
    DEFINE_NODE_TYPE_OVERLOAD(Name, Enum) \
    class Name : public SceneNode

    #define DEFINE_3D_OBJECT_TYPE(Name, Enum) \
    DEFINE_NODE_TYPE_OVERLOAD(Name, Enum) \
    class Name final : public Object3D

}; //namespace Divide

#endif //DVD_SCENE_NODE_FWD_H_
