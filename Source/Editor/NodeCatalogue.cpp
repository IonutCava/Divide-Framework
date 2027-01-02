// Copyright (c) 2026 DIVIDE-Studio

#include "Headers/NodeCatalogue.h"

#include "Core/Headers/StringHelper.h"
#include "Scenes/Headers/SceneState.h"
#include "Utility/Headers/Localization.h"

#include <IconsForkAwesome.h>

namespace Divide
{
    namespace
    {
        constexpr std::array<NodeKindInfo, to_base( NodeKind::COUNT )> g_nodeKinds // In menu order
        { {
            { ._label = "Empty Node",                ._labelKey = _ID( "EDITOR_NODE_KIND_EMPTY" ),                ._nodeName = "Node",                 ._icon = ICON_FK_ARROWS,           ._templateName = "empty" },

            { ._label = "Box",                       ._labelKey = _ID( "EDITOR_NODE_KIND_BOX" ),                  ._nodeName = "Box",                  ._icon = ICON_FK_CUBE,             ._templateName = "box",
              ._type = SceneNodeType::TYPE_BOX_3D, ._group = NodeKindGroup::SHAPES, ._placement = NodePlacement::RESTING },
            { ._label = "Sphere",                    ._labelKey = _ID( "EDITOR_NODE_KIND_SPHERE" ),               ._nodeName = "Sphere",               ._icon = ICON_FK_CIRCLE,           ._templateName = "sphere",
              ._type = SceneNodeType::TYPE_SPHERE_3D, ._group = NodeKindGroup::SHAPES, ._placement = NodePlacement::RESTING },
            { ._label = "Plane",                     ._labelKey = _ID( "EDITOR_NODE_KIND_PLANE" ),                ._nodeName = "Plane",                ._icon = ICON_FK_SQUARE,           ._templateName = "plane",
              ._type = SceneNodeType::TYPE_QUAD_3D, ._group = NodeKindGroup::SHAPES, ._placement = NodePlacement::RESTING },
            { ._label = "Infinite Plane",            ._labelKey = _ID( "EDITOR_NODE_KIND_INFINITE_PLANE" ),       ._nodeName = "Infinite Plane",       ._icon = ICON_FK_ARROWS_H,         ._templateName = "infinite_plane",
              ._type = SceneNodeType::TYPE_INFINITEPLANE, ._group = NodeKindGroup::SHAPES, ._placement = NodePlacement::TEMPLATE, ._limit = NodeKindLimit::ONE_UNDER_ROOT },

            { ._label = "3D Model...",               ._labelKey = _ID( "EDITOR_NODE_KIND_MODEL" ),                ._nodeName = "",                     ._icon = ICON_FK_BUILDING,         ._templateName = "model",
              ._type = SceneNodeType::TYPE_MESH, ._placement = NodePlacement::RESTING },

            { ._label = "Directional",               ._labelKey = _ID( "EDITOR_NODE_KIND_DIRECTIONAL_LIGHT" ),    ._nodeName = "Directional Light",    ._icon = ICON_FK_SUN,              ._templateName = "directional_light",
              ._component = ComponentType::DIRECTIONAL_LIGHT, ._group = NodeKindGroup::LIGHTS, ._placement = NodePlacement::RAISED },
            { ._label = "Point",                     ._labelKey = _ID( "EDITOR_NODE_KIND_POINT_LIGHT" ),          ._nodeName = "Point Light",          ._icon = ICON_FK_LIGHTBULB_O,      ._templateName = "point_light",
              ._component = ComponentType::POINT_LIGHT, ._group = NodeKindGroup::LIGHTS, ._placement = NodePlacement::RAISED },
            { ._label = "Spot",                      ._labelKey = _ID( "EDITOR_NODE_KIND_SPOT_LIGHT" ),           ._nodeName = "Spot Light",           ._icon = ICON_FK_DOT_CIRCLE_O,     ._templateName = "spot_light",
              ._component = ComponentType::SPOT_LIGHT, ._group = NodeKindGroup::LIGHTS, ._placement = NodePlacement::RAISED },
            { ._label = "Area",                      ._labelKey = _ID( "EDITOR_NODE_KIND_AREA_LIGHT" ),           ._nodeName = "Area Light",           ._icon = ICON_FK_TELEVISION,       ._templateName = "area_light",
              ._component = ComponentType::POINT_LIGHT, ._group = NodeKindGroup::LIGHTS, ._placement = NodePlacement::RAISED },

            { ._label = "Empty",                     ._labelKey = _ID( "EDITOR_NODE_KIND_PARTICLES_EMPTY" ),      ._nodeName = "Particles",            ._icon = ICON_FK_FIRE,             ._templateName = "particles_empty",
              ._type = SceneNodeType::TYPE_PARTICLE_EMITTER, ._group = NodeKindGroup::PARTICLES },
            { ._label = "Fire",                      ._labelKey = _ID( "EDITOR_NODE_KIND_PARTICLES_FIRE" ),       ._nodeName = "Fire",                 ._icon = ICON_FK_FIRE,             ._templateName = "particles_fire",
              ._type = SceneNodeType::TYPE_PARTICLE_EMITTER, ._group = NodeKindGroup::PARTICLES },
            { ._label = "Smoke",                     ._labelKey = _ID( "EDITOR_NODE_KIND_PARTICLES_SMOKE" ),      ._nodeName = "Smoke",                ._icon = ICON_FK_FIRE,             ._templateName = "particles_smoke",
              ._type = SceneNodeType::TYPE_PARTICLE_EMITTER, ._group = NodeKindGroup::PARTICLES },
            { ._label = "Sparks",                    ._labelKey = _ID( "EDITOR_NODE_KIND_PARTICLES_SPARKS" ),     ._nodeName = "Sparks",               ._icon = ICON_FK_FIRE,             ._templateName = "particles_sparks",
              ._type = SceneNodeType::TYPE_PARTICLE_EMITTER, ._group = NodeKindGroup::PARTICLES },
            { ._label = "Mist",                      ._labelKey = _ID( "EDITOR_NODE_KIND_PARTICLES_MIST" ),       ._nodeName = "Mist",                 ._icon = ICON_FK_FIRE,             ._templateName = "particles_mist",
              ._type = SceneNodeType::TYPE_PARTICLE_EMITTER, ._group = NodeKindGroup::PARTICLES },
            { ._label = "Decal",                     ._labelKey = _ID( "EDITOR_NODE_KIND_DECAL" ),                ._nodeName = "Decal",                ._icon = ICON_FK_STICKY_NOTE,      ._templateName = "decal",
              ._component = ComponentType::DECAL, ._group = NodeKindGroup::EFFECTS },
            { ._label = "Heat Haze",                 ._labelKey = _ID( "EDITOR_NODE_KIND_HEAT_HAZE" ),            ._nodeName = "Heat Haze",            ._icon = ICON_FK_THERMOMETER_HALF, ._templateName = "heat_haze",
              ._component = ComponentType::HEAT_HAZE, ._group = NodeKindGroup::EFFECTS, ._placement = NodePlacement::RAISED },

            { ._label = "Sky",                       ._labelKey = _ID( "EDITOR_NODE_KIND_SKY" ),                  ._nodeName = "Sky",                  ._icon = ICON_FK_CLOUD,            ._templateName = "sky",
              ._type = SceneNodeType::TYPE_SKY, ._group = NodeKindGroup::ENVIRONMENT, ._placement = NodePlacement::TEMPLATE, ._limit = NodeKindLimit::ONE_UNDER_ROOT },
            { ._label = "Terrain...",                ._labelKey = _ID( "EDITOR_NODE_KIND_TERRAIN" ),              ._nodeName = "Terrain",              ._icon = ICON_FK_TREE,             ._templateName = "terrain",
              ._type = SceneNodeType::TYPE_TERRAIN, ._group = NodeKindGroup::ENVIRONMENT, ._placement = NodePlacement::TEMPLATE, ._limit = NodeKindLimit::ONE_UNDER_ROOT },
            { ._label = "Water",                     ._labelKey = _ID( "EDITOR_NODE_KIND_WATER" ),                ._nodeName = "Water",                ._icon = ICON_FK_SHIP,             ._templateName = "water",
              ._type = SceneNodeType::TYPE_WATER, ._group = NodeKindGroup::ENVIRONMENT, ._limit = NodeKindLimit::WATER_BODIES },
            { ._label = "Reflection Probe",          ._labelKey = _ID( "EDITOR_NODE_KIND_REFLECTION_PROBE" ),     ._nodeName = "Reflection Probe",     ._icon = ICON_FK_GLOBE,            ._templateName = "reflection_probe",
              ._component = ComponentType::ENVIRONMENT_PROBE, ._group = NodeKindGroup::ENVIRONMENT, ._placement = NodePlacement::RAISED },

            { ._label = "Collision Box (invisible)", ._labelKey = _ID( "EDITOR_NODE_KIND_COLLISION_BOX" ),        ._nodeName = "Collision Box",        ._icon = ICON_FK_SQUARE_O,         ._templateName = "collision_box",
              ._type = SceneNodeType::TYPE_BOX_3D, ._group = NodeKindGroup::GAMEPLAY, ._placement = NodePlacement::RESTING },
            { ._label = "Character Controller",      ._labelKey = _ID( "EDITOR_NODE_KIND_CHARACTER_CONTROLLER" ), ._nodeName = "Character Controller", ._icon = ICON_FK_MALE,             ._templateName = "character_controller",
              ._component = ComponentType::CHARACTER_CONTROLLER, ._group = NodeKindGroup::GAMEPLAY }
        } };

        constexpr std::array<NodeKindGroupInfo, to_base( NodeKindGroup::COUNT )> g_nodeKindGroups
        { {
            { ._label = "Add",         ._labelKey = _ID( "EDITOR_ADD_NODE_MENU" ),              ._icon = ICON_FK_PLUS },
            { ._label = "3D Shape",    ._labelKey = _ID( "EDITOR_NODE_GROUP_SHAPES" ),          ._icon = ICON_FK_CUBES },
            { ._label = "Light",       ._labelKey = _ID( "EDITOR_NODE_GROUP_LIGHTS" ),          ._icon = ICON_FK_LIGHTBULB_O },
            { ._label = "Effects",     ._labelKey = _ID( "EDITOR_NODE_GROUP_EFFECTS" ),         ._icon = ICON_FK_MAGIC },
            { ._label = "Particles",   ._labelKey = _ID( "EDITOR_NODE_GROUP_PARTICLES" ),       ._icon = ICON_FK_FIRE, ._parent = NodeKindGroup::EFFECTS },
            { ._label = "Environment", ._labelKey = _ID( "EDITOR_NODE_GROUP_ENVIRONMENT" ),     ._icon = ICON_FK_CLOUD },
            { ._label = "Gameplay",    ._labelKey = _ID( "EDITOR_NODE_GROUP_GAMEPLAY" ),        ._icon = ICON_FK_GAMEPAD }
        } };

        /// Leaves room for a number, and doesn't cut a UTF-8 character
        [[nodiscard]] std::string_view ShortName( const std::string_view name ) noexcept
        {
            constexpr size_t MAX_NUMBER_LENGTH = 11u;

            size_t length = std::min<size_t>( name.size(), Str<64>::kMaxSize - MAX_NUMBER_LENGTH );
            while ( length > 0u && length < name.size() && ( static_cast<U8>( name[length] ) & 0xC0u ) == 0x80u )
            {
                --length;
            }
            return name.substr( 0u, length );
        }

        [[nodiscard]] Str<64> NumberedName( const std::string_view base, U32 number, const DELEGATE<bool, std::string_view>& isTaken )
        {
            Str<64> name;
            do
            {
                name.clear();
                Util::StringFormatTo( name, "{} {}", base, number++ );
            } while ( isTaken( std::string_view{ name.c_str(), name.size() } ) );
            return name;
        }
    }

    const NodeKindInfo& GetNodeKindInfo( const NodeKind kind ) noexcept
    {
        DIVIDE_ASSERT( kind != NodeKind::COUNT );
        return g_nodeKinds[to_base( kind )];
    }

    const NodeKindGroupInfo& GetNodeKindGroupInfo( const NodeKindGroup group ) noexcept
    {
        DIVIDE_ASSERT( group != NodeKindGroup::COUNT );
        return g_nodeKindGroups[to_base( group )];
    }

    const char* GetNodeKindLabel( const NodeKind kind )
    {
        const NodeKindInfo& info = GetNodeKindInfo( kind );
        return Locale::Get( info._labelKey, false, info._label );
    }

    const char* GetNodeKindGroupLabel( const NodeKindGroup group )
    {
        const NodeKindGroupInfo& info = GetNodeKindGroupInfo( group );
        return Locale::Get( info._labelKey, false, info._label );
    }

    const char* NodeKindBlockedReason( const NodeKind kind, const NodeAddContext& context )
    {
        if ( context._simulationPlaying )
        {
            return LOCALE_TEXT( "EDITOR_ADD_NODE_BLOCKED_PLAYING" );
        }
        if ( !context._parentIsSaved )
        {
            return LOCALE_TEXT( "EDITOR_ADD_NODE_BLOCKED_UNSAVED_PARENT" );
        }
        if ( context._parentType == SceneNodeType::TYPE_SKY || context._parentType == SceneNodeType::TYPE_INFINITEPLANE )
        {
            return LOCALE_TEXT( "EDITOR_ADD_NODE_BLOCKED_CAMERA_FOLLOW" );
        }

        const NodeKindInfo& info = GetNodeKindInfo( kind );
        switch ( info._limit )
        {
            case NodeKindLimit::ONE_UNDER_ROOT:
            {
                if ( info._type == SceneNodeType::TYPE_SKY && context._skies > 0u )
                {
                    return LOCALE_TEXT( "EDITOR_ADD_NODE_BLOCKED_HAS_SKY" );
                }
                if ( info._type == SceneNodeType::TYPE_TERRAIN && context._terrains > 0u )
                {
                    return LOCALE_TEXT( "EDITOR_ADD_NODE_BLOCKED_HAS_TERRAIN" );
                }
                if ( info._type == SceneNodeType::TYPE_INFINITEPLANE && context._infinitePlanes > 0u )
                {
                    return LOCALE_TEXT( "EDITOR_ADD_NODE_BLOCKED_HAS_INF_PLANE" );
                }
                if ( !context._parentIsRoot )
                {
                    return LOCALE_TEXT( "EDITOR_ADD_NODE_BLOCKED_ROOT_ONLY" );
                }
            } break;
            case NodeKindLimit::WATER_BODIES:
            {
                if ( context._waterBodies >= GLOBAL_WATER_BODIES_COUNT )
                {
                    return LOCALE_TEXT( "EDITOR_ADD_NODE_BLOCKED_MAX_WATER" );
                }
            } break;
            case NodeKindLimit::NONE:
            case NodeKindLimit::COUNT: break;
        }

        return nullptr;
    }

    Str<64> UniqueNodeName( const std::string_view base, const DELEGATE<bool, std::string_view>& isTaken )
    {
        const std::string_view shortName = ShortName( base );
        for ( const std::string_view name : { base, shortName } )
        {
            if ( name.size() < Str<64>::kMaxSize && !isTaken( name ) )
            {
                return Str<64>( name.data(), name.size() );
            }
        }
        return NumberedName( shortName, 2u, isTaken );
    }

    Str<64> UniqueCopyName( const std::string_view copiedName, const DELEGATE<bool, std::string_view>& isTaken )
    {
        constexpr size_t MAX_DIGITS = 4u; // Longer ones are rather a date or an ID

        std::string_view base = copiedName;
        U32 number = 1u;
        const size_t space = copiedName.find_last_of( ' ' );
        if ( space != std::string_view::npos && space > 0u )
        {
            const std::string_view digits = copiedName.substr( space + 1u );
            const bool isNumber = !digits.empty() && digits.size() <= MAX_DIGITS && digits.find_first_not_of( "0123456789" ) == std::string_view::npos;
            if ( isNumber )
            {
                base = copiedName.substr( 0u, space );
                std::from_chars( digits.data(), digits.data() + digits.size(), number );
                number = std::max( number, 1u );
            }
        }
        return NumberedName( ShortName( base ), number + 1u, isTaken );
    }

    Str<64> RenamedPart( const std::string_view partName, const std::string_view oldModelName, const std::string_view newModelName )
    {
        const std::string_view end = partName.starts_with( oldModelName ) ? partName.substr( oldModelName.size() ) : std::string_view{};
        return end.starts_with( '_' ) ? Util::StringFormat<Str<64>>( "{}{}", newModelName, end ) : Str<64>( partName.data(), partName.size() );
    }
}
