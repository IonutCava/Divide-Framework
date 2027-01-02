// Copyright (c) 2026 DIVIDE-Studio

#pragma once
#ifndef DVD_EDITOR_NODE_CATALOGUE_H_
#define DVD_EDITOR_NODE_CATALOGUE_H_

#include "ECS/Components/Headers/EditorComponent.h"
#include "Graphs/Headers/SceneNodeFwd.h"

namespace Divide
{
    enum class NodeKind : U8
    {
        EMPTY = 0,
        BOX,
        SPHERE,
        PLANE,
        INFINITE_PLANE,
        MODEL,
        DIRECTIONAL_LIGHT,
        POINT_LIGHT,
        SPOT_LIGHT,
        AREA_LIGHT,
        PARTICLES_EMPTY,
        PARTICLES_FIRE,
        PARTICLES_SMOKE,
        PARTICLES_SPARKS,
        PARTICLES_MIST,
        DECAL,
        HEAT_HAZE,
        SKY,
        TERRAIN,
        WATER,
        REFLECTION_PROBE,
        COLLISION_BOX,
        CHARACTER_CONTROLLER,
        COUNT
    };

    enum class NodeKindGroup : U8
    {
        TOP = 0,
        SHAPES,
        LIGHTS,
        EFFECTS,
        PARTICLES,
        ENVIRONMENT,
        GAMEPLAY,
        COUNT
    };

    enum class NodePlacement : U8
    {
        TEMPLATE = 0,
        ON_SURFACE,
        RESTING, ///< The lowest point of its bounds touches the surface
        RAISED,
        COUNT
    };

    enum class NodeKindLimit : U8
    {
        NONE = 0,
        ONE_UNDER_ROOT,
        WATER_BODIES,
        COUNT
    };

    struct NodeKindInfo
    {
        const char* _label = "";
        U64 _labelKey = 0u;
        const char* _nodeName = ""; ///< Empty for models: they take the name of their file
        const char* _icon = "";
        const char* _templateName = ""; ///< Node file in Paths::g_nodeTemplatesLocation, without its extension
        ComponentType _component = ComponentType::COUNT; ///< COUNT when the type alone defines the kind
        SceneNodeType _type = SceneNodeType::TYPE_TRANSFORM;
        NodeKindGroup _group = NodeKindGroup::TOP;
        NodePlacement _placement = NodePlacement::ON_SURFACE;
        NodeKindLimit _limit = NodeKindLimit::NONE;
    };

    struct NodeKindGroupInfo
    {
        const char* _label = "";
        U64 _labelKey = 0u;
        const char* _icon = "";
        NodeKindGroup _parent = NodeKindGroup::TOP;
    };

    struct NodeAddContext
    {
        size_t _skies = 0u;
        size_t _terrains = 0u;
        size_t _infinitePlanes = 0u;
        size_t _waterBodies = 0u;
        SceneNodeType _parentType = SceneNodeType::TYPE_TRANSFORM;
        bool _parentIsRoot = true;
        bool _parentIsSaved = true;
        bool _simulationPlaying = false;
    };

    [[nodiscard]] const NodeKindInfo& GetNodeKindInfo( NodeKind kind ) noexcept;
    [[nodiscard]] const NodeKindGroupInfo& GetNodeKindGroupInfo( NodeKindGroup group ) noexcept;
    [[nodiscard]] const char* GetNodeKindLabel( NodeKind kind );
    [[nodiscard]] const char* GetNodeKindGroupLabel( NodeKindGroup group );

    /// Shown to the user. nullptr if the kind can be added
    [[nodiscard]] const char* NodeKindBlockedReason( NodeKind kind, const NodeAddContext& context );

    /// "Box", then "Box 2", "Box 3"...
    [[nodiscard]] Str<64> UniqueNodeName( std::string_view base, const DELEGATE<bool, std::string_view>& isTaken );

    /// Counts on from the number at the end of the name: "Room 101" gives "Room 102"
    [[nodiscard]] Str<64> UniqueCopyName( std::string_view copiedName, const DELEGATE<bool, std::string_view>& isTaken );

    /// The name that Mesh::addSubMeshNode gives a part once its model has the new name
    [[nodiscard]] Str<64> RenamedPart( std::string_view partName, std::string_view oldModelName, std::string_view newModelName );
}

#endif //DVD_EDITOR_NODE_CATALOGUE_H_
