// Copyright (c) 2026 DIVIDE-Studio
// Copyright (c) 2009-2026 Ionut Cava

#include "Editor/Headers/UndoManager.h"
#include "Editor/Headers/Utils.h"
#include "Headers/MaterialWindow.h"
#include "Headers/PropertyWindow.h"
#include "Headers/PropertyWindowEdits.h"

#include "Core/Headers/Kernel.h"
#include "Core/Headers/PlatformContext.h"
#include "Core/Resources/Headers/ResourceCache.h"

#include "Editor/Headers/Editor.h"
#include "Editor/Headers/FieldEditStarts.h"
#include "Editor/Headers/NodeCreator.h"
#include "Geometry/Material/Headers/Material.h"
#include "Graphs/Headers/SceneNode.h"
#include "Graphs/Headers/SceneGraph.h"
#include "Graphs/Headers/SceneGraphNode.h"
#include "Managers/Headers/ProjectManager.h"
#include "Platform/Video/Headers/GFXDevice.h"
#include "Rendering/Camera/Headers/Camera.h"

#include "ECS/Components/Headers/DirectionalLightComponent.h"
#include "ECS/Components/Headers/EnvironmentProbeComponent.h"
#include "ECS/Components/Headers/PointLightComponent.h"
#include "ECS/Components/Headers/SpotLightComponent.h"
#include "ECS/Components/Headers/TransformComponent.h"

#include "Core/Math/BoundingVolumes/Headers/BoundingSphere.h"
#include "Core/Math/BoundingVolumes/Headers/OBB.h"
#include "Editor/Widgets/Headers/ImGuiExtensions.h"
#include "Editor/Widgets/Headers/TerrainWidget.h"
#include "Environment/Terrain/Headers/Terrain.h"
#include "Utility/Headers/Localization.h"

#include <IconsForkAwesome.h>
#include <imgui_internal.h>

DISABLE_MSVC_WARNING_PUSH(4127) // conditional expression is constant

namespace Divide
{
    namespace
    {
        hashMap<U64, std::tuple<Frustum, FColour3, bool>> g_debugFrustums;
        std::array<U64, 1024> s_openProperties = {};

        // Separate activate is used for stuff that does continuous value changes, e.g. colour selectors, but you only want to register the old val once
        template<typename T, bool SeparateActivate, typename Pred>
        void RegisterUndo( Editor& editor, PushConstantType Type, const T& oldVal, const T& newVal, const char* name, Pred&& dataSetter, const I64 ownerGUID = -1 )
        {
            UndoEntry<T> undo = {};
            if ( !SeparateActivate || ImGui::IsItemActivated() )
            {
                undo._oldVal = oldVal;
            }

            if ( ImGui::IsItemDeactivatedAfterEdit() )
            {
                undo._type = Type;
                undo._name = name;
                undo._newVal = newVal;
                undo._dataSetter = dataSetter;
                undo._ownerGUID = ownerGUID;
                editor.registerUndoEntry( undo );
            }
        }

        struct ScaleUndoState
        {
            float3 _scale;
            TransformComponent::ScalingMode _mode{ TransformComponent::ScalingMode::UNIFORM };

            bool operator==( const ScaleUndoState& other ) const noexcept = default;
        };

        template <typename T> struct TransformUndoState
        {
            AuthoredTransform _authored;
            T                 _value;
            U32               _simulationRun{ 0u };
        };

        template <typename T>
        [[nodiscard]] bool SameTransformUndo( const TransformUndoState<T>& lhs,
                                              const TransformUndoState<T>& rhs ) noexcept
        {
            return lhs._authored == rhs._authored && lhs._value == rhs._value;
        }

        struct TransformEditStart
        {
            AuthoredTransform               _authored;
            TransformValues                 _values;
            U32                             _simulationRun{ 0u };
            TransformComponent::ScalingMode _scalingMode{ TransformComponent::ScalingMode::UNIFORM };
        };
        FieldEditStarts<TransformEditStart> g_transformEditStarts;

        template <typename T, typename Pred>
        void RegisterTransformUndo( Editor&                      editor,
                                    const char*                  name,
                                    const TransformUndoState<T>& oldVal,
                                    const TransformUndoState<T>& newVal,
                                    const I64                    ownerGUID,
                                    Pred&&                       dataSetter )
        {
            UndoEntry<TransformUndoState<T>> undo = {};
            undo._type                            = PushConstantType::COUNT;
            undo._name                            = name;
            undo._oldVal                          = oldVal;
            undo._newVal                          = newVal;
            undo._dataSetter                      = FWD( dataSetter );
            undo._ownerGUID                       = ownerGUID;
            if ( SameTransformUndo( oldVal, newVal ) )
            {
                return;
            }
            editor.registerUndoEntry( undo );
        }

        [[nodiscard]] bool HasFixedUsage( const SceneGraphNode& node )
        {
            switch ( node.getNode().type() )
            {
                case SceneNodeType::TYPE_SUBMESH:
                case SceneNodeType::TYPE_TERRAIN:
                case SceneNodeType::TYPE_WATER:
                case SceneNodeType::TYPE_SKY:
                case SceneNodeType::TYPE_INFINITEPLANE:
                case SceneNodeType::TYPE_VEGETATION: return true;
                default: return node.parent() == nullptr || node.generated();
            }
        }

        void NodesToChange( const SceneGraphNode& node, const NodeUsageContext usage, vector<I64>& guidsOut )
        {
            if ( node.usageContext() != usage )
            {
                guidsOut.push_back( node.getGUID() );
            }

            const SceneGraphNode::ChildContainer& children = node.getChildren();
            SharedLock<SharedMutex> r_lock( children._lock );
            for ( U32 i = 0u; i < children._count; ++i )
            {
                const SceneGraphNode& child = *children._data[i];
                const bool ownPart = child.generated() || child.getNode().type() == SceneNodeType::TYPE_SUBMESH;
                if ( ownPart || usage == NodeUsageContext::NODE_DYNAMIC )
                {
                    NodesToChange( child, usage, guidsOut );
                }
            }
        }

        bool IsRequiredComponentType( SceneGraphNode* selection, const ComponentType componentType )
        {
            if ( selection != nullptr )
            {
                return selection->getNode().requiredComponentMask() & to_U32( componentType );
            }

            return false;
        }

        void SetZPlanes( Camera& camera, const float2 zPlanes )
        {
            const CameraSnapshot& snapshot = camera.snapshot();
            if ( snapshot._isOrthoCamera )
            {
                camera.setProjection( camera.orthoRect(), zPlanes );
            }
            else
            {
                camera.setProjection( snapshot._aspectRatio, snapshot._fov, zPlanes );
            }
        }

        /// A tool, not a scene edit: nothing to undo and nothing to save
        void DrawDebugViewList( const MaterialDebugFlag sceneView, Material& material )
        {
            const bool supported = material.debugViewPrograms();
            const bool available = supported && sceneView == MaterialDebugFlag::COUNT;
            const MaterialDebugFlag crtView = material.debugView();
            const bool shown = available && crtView != MaterialDebugFlag::COUNT;

            ImGui::BeginDisabled( !available );
            if ( shown )
            {
                ImGui::PushStyleColor( ImGuiCol_Text, Util::ThemeColours::Current()._paused );
            }
            const bool open = Util::BeginCombo( LOCALE_TEXT( "EDITOR_PROP_DEBUG_VIEW" ), TypeUtil::MaterialDebugFlagToString( crtView ), ImGuiComboFlags_HeightLarge );
            if ( shown )
            {
                ImGui::PopStyleColor();
            }
            if ( open )
            {
                for ( U8 i = 0u; i <= to_U8( MaterialDebugFlag::COUNT ); ++i )
                {
                    const MaterialDebugFlag view = i == 0u ? MaterialDebugFlag::COUNT : static_cast<MaterialDebugFlag>(i - 1u);
                    if ( view != MaterialDebugFlag::COUNT && !Material::ShownOnOneMaterial( view ) )
                    {
                        continue;
                    }

                    const bool isSelected = view == crtView;
                    if ( ImGui::Selectable( TypeUtil::MaterialDebugFlagToString( view ), isSelected ) )
                    {
                        material.debugView( view );
                    }
                    if ( isSelected )
                    {
                        ImGui::SetItemDefaultFocus();
                    }
                }
                ImGui::EndCombo();
            }
            if ( ImGui::IsItemHovered( ImGuiHoveredFlags_AllowWhenDisabled ) )
            {
                const char* tooltip = LOCALE_TEXT( "EDITOR_PROP_DEBUG_VIEW_TIP" );
                if ( !supported )
                {
                    tooltip = LOCALE_TEXT( "EDITOR_PROP_DEBUG_VIEW_UNSUPPORTED_TIP" );
                }
                else if ( !available )
                {
                    tooltip = LOCALE_TEXT( "EDITOR_PROP_DEBUG_VIEW_BLOCKED_TIP" );
                }
                ImGui::SetTooltip( "%s", tooltip );
            }
            ImGui::EndDisabled();
        }
    }

    PropertyWindow::PropertyWindow( Editor& parent, PlatformContext& context, const Descriptor& descriptor )
        : DockedWindow( parent, descriptor )
        , PlatformContextComponent( context )
    {
    }

    void PropertyWindow::onRemoveComponent( const EditorComponent& comp )
    {
        if ( _lockedComponent._editorComp == nullptr )
        {
            return;
        }

        if ( comp.getGUID() == _lockedComponent._editorComp->getGUID() )
        {
            _lockedComponent = { nullptr, nullptr };
        }
    }

    bool PropertyWindow::drawCamera( Camera* cam )
    {
        bool sceneChanged = false;
        if ( cam == nullptr )
        {
            return false;
        }

        const char* camName = cam->resourceName().c_str();
        const U64 camID = _ID( camName );
        const CameraEditTarget target{ camID, cam->getGUID() };
        ImGui::PushID( to_I32( camID ) * 54321 );

        if ( ImGui::CollapsingHeader( camName, ImGuiTreeNodeFlags_DefaultOpen ) )
        {
            const char* modeStr = TypeUtil::CameraModeToString( cam->mode() );
            ImGui::PushID( modeStr );
            ImGui::LabelText( "", LOCALE_TEXT( "EDITOR_PROP_CAMERA_MODE" ), modeStr );
            ImGui::PopID();

            ImGui::Separator();
            Util::PushNarrowLabelWidth();
            {
                constexpr const char* CamMoveLabels[] = {
                       "R", "U", "F"
                };


                float3 eye = cam->snapshot()._eye;
                EditorComponentField camField = {};
                camField._name = LOCALE_TEXT( "EDITOR_PROP_CAM_EYE" );
                camField._labels = CamMoveLabels;
                camField._basicType = PushConstantType::VEC3;
                camField._type = EditorComponentFieldType::PUSH_TYPE;
                camField._readOnly = false;
                camField._data = eye._v;
                camField._undoOwnerGUID = target._guid;
                camField._dataSetter = target.setter<float3>( []( Camera& live, const float3& value )
                {
                    live.setEye( value );
                } );
                sceneChanged = processField( camField ) || sceneChanged;
            }
            {
                constexpr const char* CamRotateLabels[] = {
                    "P", "Y", "R"
                };

                vec3<Angle::DEGREES_F> euler = cam->euler();
                EditorComponentField camField = {};
                camField._name = LOCALE_TEXT( "EDITOR_PROP_CAM_EULER" );
                camField._labels = CamRotateLabels;
                camField._tooltip = LOCALE_TEXT( "EDITOR_PROP_CAM_EULER_TIP" );
                camField._basicType = PushConstantType::VEC3;
                camField._type = EditorComponentFieldType::PUSH_TYPE;
                camField._readOnly = false;
                camField._data = euler._v;
                camField._undoOwnerGUID = target._guid;
                camField._dataSetter = target.setter<vec3<Angle::DEGREES_F>>( []( Camera& live, const vec3<Angle::DEGREES_F>& value )
                {
                    live.setRotation( value );
                } );
                sceneChanged = processField( camField ) || sceneChanged;
            }
            const bool orbits = cam->mode() == Camera::Mode::ORBIT || cam->mode() == Camera::Mode::THIRD_PERSON;
            if ( !orbits )
            {
                F32 speed = cam->speedFactor().move;
                EditorComponentField camField = {};
                camField._name = LOCALE_TEXT( "EDITOR_PROP_CAM_MOVE_SPEED" );
                camField._tooltip = LOCALE_TEXT( "EDITOR_PROP_CAM_MOVE_SPEED_TIP" );
                camField._range = { std::min( speed, Config::EditorCamera::MIN_SPEED ), Config::EditorCamera::MAX_SPEED };
                camField._resetValue = Config::EditorCamera::DEFAULT_SPEED;
                camField._basicType = PushConstantType::FLOAT;
                camField._type = EditorComponentFieldType::PUSH_TYPE;
                camField._readOnly = false;
                camField._data = &speed;
                camField._undoOwnerGUID = target._guid;
                camField._dataSetter = target.setter<F32>( []( Camera& live, const F32 value )
                {
                    live.speedFactor().move = value;
                } );
                sceneChanged = processField( camField ) || sceneChanged;
            }
            else
            {
                F32 speed = cam->speedFactor().zoom;
                EditorComponentField camField = {};
                camField._name = LOCALE_TEXT( "EDITOR_PROP_CAM_ZOOM_SPEED" );
                camField._range = { std::min( speed, Config::EditorCamera::MIN_SPEED ), Config::EditorCamera::MAX_SPEED };
                camField._resetValue = Camera::GetUtilityCamera( Camera::UtilityCamera::DEFAULT )->speedFactor().zoom;
                camField._basicType = PushConstantType::FLOAT;
                camField._type = EditorComponentFieldType::PUSH_TYPE;
                camField._readOnly = false;
                camField._data = &speed;
                camField._undoOwnerGUID = target._guid;
                camField._dataSetter = target.setter<F32>( []( Camera& live, const F32 value )
                {
                    live.speedFactor().zoom = value;
                } );
                sceneChanged = processField( camField ) || sceneChanged;
            }
            {
                F32 speed = cam->speedFactor().turn;
                EditorComponentField camField = {};
                camField._name = LOCALE_TEXT( "EDITOR_PROP_CAM_TURN_SPEED" );
                camField._tooltip = LOCALE_TEXT( "EDITOR_PROP_CAM_TURN_SPEED_TIP" );
                camField._range = { std::min( speed, 1.f ), 360.f };
                camField._resetValue = Config::EditorCamera::KEY_TURN_SPEED;
                camField._basicType = PushConstantType::FLOAT;
                camField._type = EditorComponentFieldType::PUSH_TYPE;
                camField._readOnly = false;
                camField._data = &speed;
                camField._undoOwnerGUID = target._guid;
                camField._dataSetter = target.setter<F32>( []( Camera& live, const F32 value )
                {
                    live.speedFactor().turn = value;
                } );
                sceneChanged = processField( camField ) || sceneChanged;
            }
            {
                float3 fwd = cam->viewMatrix().getForwardDirection();
                EditorComponentField camField = {};
                camField._name = LOCALE_TEXT( "EDITOR_PROP_CAM_FORWARD" );
                camField._basicType = PushConstantType::VEC3;
                camField._type = EditorComponentFieldType::PUSH_TYPE;
                camField._readOnly = true;
                camField._data = fwd._v;
                sceneChanged = processField( camField ) || sceneChanged;
            }
            const Camera* defaultCamera = Camera::GetUtilityCamera( Camera::UtilityCamera::DEFAULT );
            {
                F32 aspect = cam->snapshot()._aspectRatio;
                EditorComponentField camField = {};
                camField._resetValue = defaultCamera->snapshot()._aspectRatio;
                camField._name = LOCALE_TEXT( "EDITOR_PROP_CAM_ASPECT" );
                camField._basicType = PushConstantType::FLOAT;
                camField._type = EditorComponentFieldType::PUSH_TYPE;
                camField._readOnly = false;
                camField._data = &aspect;
                camField._undoOwnerGUID = target._guid;
                camField._dataSetter = target.setter<F32>( []( Camera& live, const F32 value )
                {
                    live.setAspectRatio( value );
                } );
                sceneChanged = processField( camField ) || sceneChanged;
            }
            {
                F32 verticalFoV = cam->snapshot()._fov;
                EditorComponentField camField = {};
                camField._name = LOCALE_TEXT( "EDITOR_PROP_CAM_FOV_VERTICAL" );
                camField._resetValue = Config::EditorCamera::VERTICAL_FOV_DEGREES;
                camField._basicType = PushConstantType::FLOAT;
                camField._type = EditorComponentFieldType::PUSH_TYPE;
                camField._readOnly = false;
                camField._data = &verticalFoV;
                camField._undoOwnerGUID = target._guid;
                camField._dataSetter = target.setter<F32>( []( Camera& live, const F32 value )
                {
                    live.setVerticalFoV( Angle::DEGREES_F{ value } );
                } );
                sceneChanged = processField( camField ) || sceneChanged;
            }
            {
                const float2 defaultZPlanes = defaultCamera->snapshot()._zPlanes;
                float2 zPlanes = cam->snapshot()._zPlanes;
                EditorComponentField camField = {};
                camField._basicType = PushConstantType::FLOAT;
                camField._type = EditorComponentFieldType::PUSH_TYPE;
                camField._readOnly = false;
                camField._undoOwnerGUID = target._guid;

                camField._name = LOCALE_TEXT( "EDITOR_PROP_CAM_NEAR_PLANE" );
                camField._data = &zPlanes.min;
                camField._resetValue = defaultZPlanes.min;
                camField._dataSetter = target.setter<F32>( []( Camera& live, const F32 value )
                {
                    SetZPlanes( live, { value, live.snapshot()._zPlanes.max } );
                } );
                sceneChanged = processField( camField ) || sceneChanged;

                camField._name = LOCALE_TEXT( "EDITOR_PROP_CAM_FAR_PLANE" );
                camField._data = &zPlanes.max;
                camField._resetValue = defaultZPlanes.max;
                camField._dataSetter = target.setter<F32>( []( Camera& live, const F32 value )
                {
                    SetZPlanes( live, { live.snapshot()._zPlanes.min, value } );
                } );
                sceneChanged = processField( camField ) || sceneChanged;
            }
            if ( cam->snapshot()._isOrthoCamera )
            {
                float4 orthoRect = cam->orthoRect();
                EditorComponentField camField = {};
                camField._name = LOCALE_TEXT( "EDITOR_PROP_CAM_ORTHO" );
                camField._basicType = PushConstantType::VEC4;
                camField._type = EditorComponentFieldType::PUSH_TYPE;
                camField._readOnly = false;
                camField._data = orthoRect._v;
                camField._undoOwnerGUID = target._guid;
                camField._dataSetter = target.setter<float4>( []( Camera& live, const float4& value )
                {
                    live.setProjection( value, live.snapshot()._zPlanes );
                } );
                sceneChanged = processField( camField ) || sceneChanged;
            }
            {
                mat4<F32> viewMatrix = cam->viewMatrix();
                EditorComponentField worldMatrixField = {};
                worldMatrixField._name = LOCALE_TEXT( "EDITOR_PROP_CAM_VIEW_MATRIX" );
                worldMatrixField._basicType = PushConstantType::MAT4;
                worldMatrixField._type = EditorComponentFieldType::PUSH_TYPE;
                worldMatrixField._readOnly = true;
                worldMatrixField._data = &viewMatrix;
                if ( processBasicField( worldMatrixField ) )
                {
                    // Value changed
                }
            }
            {
                mat4<F32> projMatrix = cam->projectionMatrix();
                EditorComponentField projMatrixField;
                projMatrixField._basicType = PushConstantType::MAT4;
                projMatrixField._type = EditorComponentFieldType::PUSH_TYPE;
                projMatrixField._readOnly = true;
                projMatrixField._name = LOCALE_TEXT( "EDITOR_PROP_CAM_PROJ_MATRIX" );
                projMatrixField._data = &projMatrix;
                if ( processBasicField( projMatrixField ) )
                {
                    // Value changed
                }
            }
            {
                ImGui::Separator();
                bool drawFustrum = g_debugFrustums.find( camID ) != eastl::cend( g_debugFrustums );
                ImGui::PushID( to_I32( camID ) * 123456 );
                if ( ImGui::Checkbox( LOCALE_TEXT( "EDITOR_PROP_CAM_DRAW_FRUSTUM" ), &drawFustrum ) )
                {
                    if ( drawFustrum )
                    {
                        g_debugFrustums[camID] = { cam->getFrustum(), DefaultColours::GREEN, true };
                    }
                    else
                    {
                        g_debugFrustums.erase( camID );
                    }
                }
                if ( drawFustrum )
                {
                    auto& [frust, colour, realtime] = g_debugFrustums[camID];
                    ImGui::Checkbox( LOCALE_TEXT( "EDITOR_PROP_CAM_UPDATE_REALTIME" ), &realtime );
                    const bool update = realtime || ImGui::Button( LOCALE_TEXT( "EDITOR_PROP_CAM_UPDATE_FRUSTUM" ) );
                    if ( update )
                    {
                        frust = cam->getFrustum();
                    }
                    ImGui::PushID( cam->resourceName().c_str() );
                    Util::ColorEdit3( LOCALE_TEXT( "EDITOR_PROP_CAM_FRUSTUM_COLOUR" ), colour );
                    ImGui::PopID();
                }
                ImGui::PopID();
            }
            if ( orbits )
            {
                {
                    F32 radius = cam->maxRadius();
                    EditorComponentField camField = {};
                    camField._name = LOCALE_TEXT( "EDITOR_PROP_CAM_MAX_RADIUS" );
                    camField._basicType = PushConstantType::FLOAT;
                    camField._type = EditorComponentFieldType::PUSH_TYPE;
                    camField._readOnly = false;
                    camField._data = &radius;
                    camField._undoOwnerGUID = target._guid;
                    camField._dataSetter = target.setter<F32>( []( Camera& live, const F32 value )
                    {
                        live.maxRadius( value );
                    } );
                    sceneChanged = processField( camField ) || sceneChanged;
                }
                {
                    F32 radius = cam->minRadius();
                    EditorComponentField camField = {};
                    camField._name = LOCALE_TEXT( "EDITOR_PROP_CAM_MIN_RADIUS" );
                    camField._basicType = PushConstantType::FLOAT;
                    camField._type = EditorComponentFieldType::PUSH_TYPE;
                    camField._readOnly = false;
                    camField._data = &radius;
                    camField._undoOwnerGUID = target._guid;
                    camField._dataSetter = target.setter<F32>( []( Camera& live, const F32 value )
                    {
                        live.minRadius( value );
                    } );
                    sceneChanged = processField( camField ) || sceneChanged;
                }
                {
                    F32 radius = cam->curRadius();
                    EditorComponentField camField = {};
                    camField._name = LOCALE_TEXT( "EDITOR_PROP_CAM_CURRENT_RADIUS" );
                    camField._basicType = PushConstantType::FLOAT;
                    camField._type = EditorComponentFieldType::PUSH_TYPE;
                    camField._readOnly = false;
                    camField._data = &radius;
                    camField._undoOwnerGUID = target._guid;
                    camField._dataSetter = target.setter<F32>( []( Camera& live, const F32 value )
                    {
                        live.curRadius( value );
                    } );
                    sceneChanged = processField( camField ) || sceneChanged;
                }
            }

            Util::PopNarrowLabelWidth();
        }
        ImGui::PopID();

        return sceneChanged;
    }

    void PropertyWindow::backgroundUpdateInternal()
    {
        PROFILE_SCOPE_AUTO( Profiler::Category::GUI );

        I64 guid = 12344231;
        for ( const auto& it : g_debugFrustums )
        {
            const auto& [frustum, colour, realtime] = it.second;
            IM::FrustumDescriptor descriptor;
            descriptor.frustum = frustum;
            descriptor.colour = Util::ToByteColour( colour );
            _context.gfx().debugDrawFrustum( guid++, descriptor );
        }
    }

    bool PropertyWindow::printComponent( SceneGraphNode* sgnNode, EditorComponent* comp, const F32 xOffset, const F32 smallButtonWidth )
    {
        PROFILE_SCOPE_AUTO( Profiler::Category::GUI );

        bool sceneChanged = false;

        bool isLockedField = false;
        bool fieldWasOpen = false;

        if ( _lockedComponent._editorComp != nullptr && _lockedComponent._editorComp->getGUID() == comp->getGUID() )
        {
            fieldWasOpen = true;
            isLockedField = true;
        }

        // always keep transforms open by default for convenience
        const bool fieldAlwaysOpen = comp->componentType() == ComponentType::TRANSFORM || comp->componentType() == ComponentType::COUNT;

        const string fieldNameStr = fieldWasOpen ? Util::StringFormat( "{} ({})", comp->name().c_str(), _lockedComponent._parentSGN->name().c_str() ) : comp->name().c_str();
        const char* fieldName = fieldNameStr.c_str();
        const U64 fieldHash = _ID( fieldName );
        if ( !isLockedField )
        {
            for ( const U64 p : s_openProperties )
            {
                if ( p == fieldHash )
                {
                    fieldWasOpen = true;
                    break;
                }
            }
        }
        if ( comp->fields().empty() )
        {
            ImGui::BeginDisabled();
            ImGui::CollapsingHeader( fieldName, ImGuiTreeNodeFlags_Leaf | ImGuiTreeNodeFlags_Bullet );
            ImGui::EndDisabled();
        }
        else
        {
            const bool open = ImGui::CollapsingHeader( fieldName, ImGuiTreeNodeFlags_OpenOnArrow | ImGuiTreeNodeFlags_SpanAvailWidth | ( fieldWasOpen || fieldAlwaysOpen ? ImGuiTreeNodeFlags_DefaultOpen : 0u ) );
            if ( ImGui::BeginPopupContextItem() )
            {
                if ( ImGui::MenuItem( ImGui::LocalisedIconLabel( ICON_FK_SEARCH, LOCALE_TEXT( "EDITOR_PROP_INSPECT_MEMORY" ) ).c_str() ) )
                {
                    Attorney::EditorGeneralWidget::inspectMemory( _context.editor(), std::make_pair( comp, sizeof( EditorComponent ) ) );
                }
                ImGui::EndPopup();
            }
            if ( open )
            {
                if ( !fieldWasOpen )
                {
                    for ( U64& p : s_openProperties )
                    {
                        if ( p == 0u )
                        {
                            p = fieldHash;
                            break;
                        }
                    }
                }

                ImGui::NewLine();
                if ( !isLockedField && comp->componentType() != ComponentType::COUNT && !IsRequiredComponentType( sgnNode, comp->componentType() ) )
                {
                    ImGui::SameLine( xOffset );
                    if ( ImGui::Button( ImGui::LocalisedIconLabel( ICON_FK_MINUS, LOCALE_TEXT( "EDITOR_PROP_REMOVE_BTN" ) ).c_str(), ImVec2( smallButtonWidth, 20 ) ) )
                    {
                        Attorney::EditorGeneralWidget::inspectMemory( _context.editor(), std::make_pair( nullptr, 0 ) );

                        if ( Attorney::EditorGeneralWidget::removeComponent( _context.editor(), sgnNode, comp->componentType() ) )
                        {
                            sceneChanged = true;
                            return true;
                        }
                    }
                }
                ImGui::SameLine( ImGui::GetWindowSize().x - 80.f );
                bool fieldLocked = _lockedComponent._editorComp != nullptr && _lockedComponent._editorComp->getGUID() == comp->getGUID();
                ImGui::PushID( to_I32( fieldHash ) );
                if ( ImGui::Checkbox( ICON_FK_LOCK"  ", &fieldLocked ) )
                {
                    if ( !fieldLocked )
                    {
                        _lockedComponent = { nullptr, nullptr };
                    }
                    else
                    {
                        _lockedComponent = { comp, sgnNode };
                    }
                }
                ImGui::PopID();
                if ( ImGui::IsItemHovered() )
                {
                    ImGui::SetTooltip( "%s", LOCALE_TEXT( "EDITOR_PROP_LOCK_COMP_TIP" ) );
                    skipAutoTooltip( true );
                }
                ImGui::Separator();
                vector<EditorComponentField>& fields = Attorney::EditorComponentEditor::fields( *comp );
                PointLightComponent* point = comp->componentType() == ComponentType::POINT_LIGHT ? sgnNode->get<PointLightComponent>() : nullptr;
                for ( EditorComponentField& field : fields )
                {
                    if ( field._hidden )
                    {
                        continue;
                    }
                    if ( point != nullptr )
                    {
                        const RectangleEmitter& panel = point->rectangle();
                        const bool punctualField = field._data == &point->intensity() || field._data == &point->shadowSourceRadius();
                        const bool panelField = field._data == &panel._size || field._data == &panel._radiance;
                        if ( panel._enabled ? punctualField : panelField )
                        {
                            continue;
                        }
                    }
                    if ( field._type == EditorComponentFieldType::MATERIAL )
                    {
                        drawMaterialCard( *sgnNode, *field.getPtr<Material>() );
                    }
                    else if ( processField( field ) && !field._readOnly )
                    {
                        Attorney::EditorComponentEditor::onChanged( *comp, field );
                        sceneChanged = true;
                    }
                    ImGui::Spacing();
                }
                const U32 componentMask = sgnNode->componentMask();
                if ( componentMask & to_base(ComponentType::ENVIRONMENT_PROBE ) )
                {
                    const EnvironmentProbeComponent* probe = sgnNode->get<EnvironmentProbeComponent>();
                    if ( probe != nullptr )
                    {
                        Str<128> probeText;
                        Util::StringFormatTo( probeText, LOCALE_TEXT( "EDITOR_PROP_PROBE_ID" ), probe->getGUID() );
                        ImGui::TextUnformatted( probeText.c_str() );
                    }
                }
                Light* light = nullptr;
                if ( componentMask & to_base(ComponentType::SPOT_LIGHT ) )
                {
                    light = sgnNode->get<SpotLightComponent>();
                }
                else if ( componentMask & to_base(ComponentType::POINT_LIGHT ) )
                {
                    light = sgnNode->get<PointLightComponent>();
                }
                else if ( componentMask & to_base(ComponentType::DIRECTIONAL_LIGHT ) )
                {
                    light = sgnNode->get<DirectionalLightComponent>();
                }
                if ( light != nullptr )
                {
                    if ( light->castsShadows() )
                    {
                        if ( ImGui::CollapsingHeader( ImGui::LocalisedLabel( LOCALE_TEXT( "EDITOR_PROP_LIGHT_SHADOW_SETTINGS" ), "Light Shadow Settings" ).c_str(), ImGuiTreeNodeFlags_OpenOnArrow | ImGuiTreeNodeFlags_SpanAvailWidth ) )
                        {
                            ImGui::Text( LOCALE_TEXT( "EDITOR_PROP_SHADOW_OFFSET" ), to_U32( light->getShadowArrayOffset() ) );

                            switch ( light->getLightType() )
                            {
                                case LightType::POINT:
                                {
                                    for ( U8 face = 0u; face < 6u; ++face )
                                    {
                                        Camera* shadowCamera = ShadowMap::shadowCameras( ShadowType::CUBEMAP )[face];
                                        if ( drawCamera( shadowCamera ) )
                                        {
                                            sceneChanged = true;
                                        }
                                    }

                                } break;

                                case LightType::SPOT:
                                {
                                    Camera* shadowCamera = ShadowMap::shadowCameras( ShadowType::SINGLE ).front();
                                    if ( drawCamera( shadowCamera ) )
                                    {
                                        sceneChanged = true;
                                    }
                                } break;

                                case LightType::DIRECTIONAL:
                                {
                                    DirectionalLightComponent* dirLight = static_cast<DirectionalLightComponent*>(light);
                                    for ( U8 split = 0u; split < dirLight->csmSplitCount(); ++split )
                                    {
                                        Camera* shadowCamera = ShadowMap::shadowCameras( ShadowType::CSM )[split];
                                        if ( drawCamera( shadowCamera ) )
                                        {
                                            sceneChanged = true;
                                        }
                                    }
                                } break;

                                default:
                                case LightType::COUNT:
                                {
                                    DIVIDE_UNEXPECTED_CALL();
                                }
                            }
                        }
                    }

                    if ( ImGui::CollapsingHeader( ImGui::LocalisedLabel( LOCALE_TEXT( "EDITOR_PROP_SCENE_SHADOW_SETTINGS" ), "Scene Shadow Settings" ).c_str(), ImGuiTreeNodeFlags_OpenOnArrow | ImGuiTreeNodeFlags_SpanAvailWidth ) )
                    {
                        auto& projectManager = context().kernel().projectManager();
                        Scene* activeScene = projectManager->activeProject()->getActiveScene();
                        auto& activeSceneState = activeScene->state();

                        {
                            F32 bleedBias = activeSceneState->lightBleedBias();
                            EditorComponentField tempField = {};
                            tempField._name = LOCALE_TEXT( "EDITOR_PROP_LIGHT_BLEED_BIAS" );
                            tempField._basicType = PushConstantType::FLOAT;
                            tempField._type = EditorComponentFieldType::PUSH_TYPE;
                            tempField._readOnly = false;
                            tempField._data = &bleedBias;
                            tempField._format = "%.6f";
                            tempField._range = { 0.0f, 1.0f };
                            tempField._undoOwnerGUID = activeScene->getGUID();
                            tempField._dataGetter = [sceneState = activeSceneState.get()]( void* out, [[maybe_unused]] void* user_data) noexcept
                            {
                                *static_cast<F32*>(out) = sceneState->lightBleedBias();
                            };
                            tempField._dataSetter = [sceneState = activeSceneState.get()]( const void* bias, [[maybe_unused]] void* user_data) noexcept
                            {
                                sceneState->lightBleedBias( *static_cast<const F32*>(bias) );
                            };
                            sceneChanged = processField( tempField ) || sceneChanged;
                        }
                        {
                            F32 shadowVariance = activeSceneState->minShadowVariance();
                            EditorComponentField tempField = {};
                            tempField._name = LOCALE_TEXT( "EDITOR_PROP_MIN_SHADOW_VARIANCE" );
                            tempField._basicType = PushConstantType::FLOAT;
                            tempField._type = EditorComponentFieldType::PUSH_TYPE;
                            tempField._readOnly = false;
                            tempField._data = &shadowVariance;
                            tempField._range = { 1e-9f, 0.99999f };
                            tempField._format = "%.2e";
                            tempField._undoOwnerGUID = activeScene->getGUID();
                            tempField._dataGetter = [sceneState = activeSceneState.get()]( void* out, [[maybe_unused]] void* user_data) noexcept
                            {
                                *static_cast<F32*>(out) = sceneState->minShadowVariance();
                            };
                            tempField._dataSetter = [sceneState = activeSceneState.get()]( const void* variance, [[maybe_unused]] void* user_data) noexcept
                            {
                                sceneState->minShadowVariance( *static_cast<const F32*>(variance) );
                            };
                            sceneChanged = processField( tempField ) || sceneChanged;
                        }
                    }
                }
            }
            else
            {
                for ( U64& p : s_openProperties )
                {
                    if ( p == fieldHash )
                    {
                        p = 0u;
                        break;
                    }
                }
            }
        }
        return sceneChanged;
    }

    bool PropertyWindow::drawStaticToggle( const SceneGraphNode& sgnNode )
    {
        const bool parentMoves = sgnNode.parent() != nullptr && sgnNode.parent()->usageContext() == NodeUsageContext::NODE_DYNAMIC;
        const bool fixed = HasFixedUsage( sgnNode );

        bool isStatic = sgnNode.usageContext() == NodeUsageContext::NODE_STATIC;
        ImGui::BeginDisabled( fixed || ( parentMoves && !isStatic ) );
        const bool changed = ImGui::Checkbox( ImGui::LocalisedLabel( LOCALE_TEXT( "EDITOR_PROP_STATIC" ), "Static" ).c_str(), &isStatic );
        ImGui::EndDisabled();
        if ( ImGui::IsItemHovered( ImGuiHoveredFlags_AllowWhenDisabled ) )
        {
            ImGui::SetTooltip( "%s", fixed         ? LOCALE_TEXT( "EDITOR_PROP_STATIC_TIP_FIXED" )
                                     : parentMoves ? LOCALE_TEXT( "EDITOR_PROP_STATIC_TIP_PARENT_MOVES" )
                                                   : LOCALE_TEXT( "EDITOR_PROP_STATIC_TIP_DEFAULT" ) );
            skipAutoTooltip( true );
        }
        if ( !changed )
        {
            return false;
        }

        vector<I64> guids;
        NodesToChange( sgnNode, isStatic ? NodeUsageContext::NODE_STATIC : NodeUsageContext::NODE_DYNAMIC, guids );

        UndoEntry<bool> undo = {};
        undo._type = PushConstantType::BOOL;
        undo._name = LOCALE_TEXT( "EDITOR_PROP_STATIC" );
        undo._ownerGUID = sgnNode.get<TransformComponent>()->editorComponent().getGUID();
        undo._oldVal = !isStatic;
        undo._newVal = isStatic;
        undo._dataSetter = [this, guids]( const bool& value )
        {
            for ( const I64 guid : guids )
            {
                if ( SceneGraphNode* target = node( guid ) )
                {
                    SetUsageUnderParent( *target, value ? NodeUsageContext::NODE_STATIC : NodeUsageContext::NODE_DYNAMIC );
                }
            }
        };
        undo._dataSetter( isStatic );
        _parent.registerUndoEntry( undo );
        return true;
    }

    bool PropertyWindow::drawSunToggle( const SceneGraphNode& sgnNode )
    {
        DirectionalLightComponent* light = sgnNode.get<DirectionalLightComponent>();
        if ( light == nullptr )
        {
            return false;
        }

        Scene* activeScene = context().kernel().projectManager()->activeProject()->getActiveScene();
        const DirectionalLightComponent* currentSun = activeScene->findSun();
        bool isSun = currentSun == light;
        const bool changed = ImGui::Checkbox( ImGui::LocalisedLabel( LOCALE_TEXT( "EDITOR_PROP_USE_AS_SUN" ), "Use as sun" ).c_str(), &isSun );
        if ( ImGui::IsItemHovered() )
        {
            const bool replacesSun = currentSun != nullptr && currentSun != light;
            if ( replacesSun )
            {
                ImGui::SetTooltip( LOCALE_TEXT( "EDITOR_PROP_USE_AS_SUN_TIP_REPLACES" ), currentSun->sgn()->name().c_str() );
            }
            else
            {
                ImGui::SetTooltip( "%s", LOCALE_TEXT( "EDITOR_PROP_USE_AS_SUN_TIP" ) );
            }
            skipAutoTooltip( true );
        }
        if ( !changed )
        {
            return false;
        }

        UndoEntry<I64> undo = {};
        undo._name = LOCALE_TEXT( "EDITOR_PROP_USE_AS_SUN" );
        undo._ownerGUID = light->editorComponent().getGUID();
        undo._oldVal = currentSun != nullptr ? currentSun->sgn()->getGUID() : I64{ -1 };
        undo._newVal = isSun ? sgnNode.getGUID() : I64{ -1 };
        undo._dataSetter = [this,
                            activeScene,
                            becameSun     = isSun,
                            lightGUID     = sgnNode.getGUID(),
                            transform     = sgnNode.get<TransformComponent>()->getLocalValues(),
                            colour        = light->getDiffuseColour(),
                            castsShadows  = light->castsShadows(),
                            oldSunGUID    = undo._oldVal,
                            oldSunShadows = currentSun != nullptr && currentSun->castsShadows()]( const I64& sunGUID )
        {
            const SceneGraphNode* sunNode = node( sunGUID );
            if ( sunNode == nullptr && sunGUID == lightGUID )
            {
                return;
            }
            DirectionalLightComponent* sun = sunNode != nullptr ? sunNode->get<DirectionalLightComponent>() : nullptr;
            activeScene->setSun( sun );
            if ( sun != nullptr && sunGUID == oldSunGUID )
            {
                sun->castsShadows( oldSunShadows ); // The link to the sky turned them on
            }

            // The day and night cycle changed these while the light was the sun
            const SceneGraphNode* formerSun = becameSun && sunGUID != lightGUID ? node( lightGUID ) : nullptr;
            if ( formerSun != nullptr )
            {
                DirectionalLightComponent* formerLight = formerSun->get<DirectionalLightComponent>();
                formerLight->setDiffuseColour( colour );
                formerLight->castsShadows( castsShadows );
                formerSun->get<TransformComponent>()->setTransform( transform );
            }
        };
        undo._dataSetter( undo._newVal );
        _parent.registerUndoEntry( undo );
        return true;
    }

    void PropertyWindow::drawInternal()
    {
        PROFILE_SCOPE_AUTO( Divide::Profiler::Category::GUI );

        constexpr F32 buttonWidth = 105.0f;
        constexpr F32 smallButtonWidth = 90.0f;

        skipAutoTooltip( false );

        bool sceneChanged = false;
        const F32 xOffset = std::max( (ImGui::GetWindowSize().x - smallButtonWidth) * 0.5f, 0.f );
        I64 lockedGUID = -1;
        if ( _lockedComponent._editorComp != nullptr )
        {
            lockedGUID = _lockedComponent._editorComp->getGUID();
            sceneChanged = printComponent( _lockedComponent._parentSGN, _lockedComponent._editorComp, xOffset, smallButtonWidth );
        }

        const Selections crtSelections = selections();
        const bool hasSelections = crtSelections._selectionCount > 0u;

        bool lockSolutionExplorer = false;
        Camera* selectedCamera = Attorney::EditorPropertyWindow::getSelectedCamera( _parent );
        if ( selectedCamera != nullptr )
        {
            sceneChanged = drawCamera( selectedCamera );
        }
        else if ( hasSelections )
        {
            for ( U8 i = 0u; i < crtSelections._selectionCount; ++i )
            {
                SceneGraphNode* sgnNode = node( crtSelections._selections[i] );
                if ( sgnNode != nullptr )
                {
                    ImGui::PushID( sgnNode->name().c_str() );

                    bool enabled = sgnNode->hasFlag( SceneGraphNode::Flags::ACTIVE );
                    if ( ImGui::Checkbox( Util::StringFormat( "{} {}", getIconForNode( sgnNode ), sgnNode->name().c_str() ).c_str(), &enabled ) )
                    {
                        if ( enabled )
                        {
                            sgnNode->setFlag( SceneGraphNode::Flags::ACTIVE );
                        }
                        else
                        {
                            sgnNode->clearFlag( SceneGraphNode::Flags::ACTIVE );
                        }
                        sceneChanged = true;
                    }
                    if ( ImGui::IsItemHovered() )
                    {
                        ImGui::SetTooltip( "%s", LOCALE_TEXT( "EDITOR_PROP_NODE_ACTIVE_TIP" ) );
                        skipAutoTooltip( true );
                    }

                    ImGui::SameLine( ImGui::GetWindowSize().x - 80.f );
                    bool selectionLocked = sgnNode->hasFlag( SceneGraphNode::Flags::SELECTION_LOCKED );
                    if ( ImGui::Checkbox( ICON_FK_LOCK"  ", &selectionLocked ) )
                    {
                        if ( selectionLocked )
                        {
                            sgnNode->setFlag( SceneGraphNode::Flags::SELECTION_LOCKED );
                        }
                        else
                        {
                            sgnNode->clearFlag( SceneGraphNode::Flags::SELECTION_LOCKED );
                        }
                    }
                    if ( ImGui::IsItemHovered() )
                    {
                        ImGui::SetTooltip( "%s", LOCALE_TEXT( "EDITOR_PROP_SELECTION_LOCK_TIP" ) );
                        skipAutoTooltip( true );
                    }
                    if ( selectionLocked )
                    {
                        lockSolutionExplorer = true;
                    }
                    ImGui::Separator();

                    sceneChanged = drawStaticToggle( *sgnNode ) || sceneChanged;
                    sceneChanged = drawSunToggle( *sgnNode ) || sceneChanged;
                    ImGui::Separator();
                    if ( crtSelections._selectionCount == 1u && sgnNode->getNode().type() == SceneNodeType::TYPE_TERRAIN )
                    {
                        Attorney::EditorGeneralWidget::terrainWidget( _parent ).drawProperties( GetVariable( sgnNode->getNode<Terrain>().descriptor(), "descriptor" ), sgnNode->getGUID() );
                    }

                    EditorComponent* nodeComp = sgnNode->node()->editorComponent();
                    if ( nodeComp != nullptr && lockedGUID != nodeComp->getGUID() && printComponent( sgnNode, nodeComp, xOffset, smallButtonWidth))
                    {
                        sceneChanged = true;
                    }

                    for ( SGNComponent* nodeComponent : Attorney::SceneGraphNodeEditor::components( sgnNode ) )
                    {
                        EditorComponent& comp = nodeComponent->editorComponent();
                        if ( lockedGUID != comp.getGUID() && printComponent( sgnNode, &comp, xOffset, smallButtonWidth ) )
                        {
                            sceneChanged = true;
                        }
                    }
                    ImGui::Separator();
                    ImGui::NewLine();
                    ImGui::NewLine();
                    ImGui::SameLine( ImGui::GetWindowSize().x * 0.5f - (buttonWidth * 0.5f) );
                    if ( ImGui::Button( ImGui::LocalisedIconLabel( ICON_FK_FLOPPY_O, LOCALE_TEXT( "EDITOR_PROP_SAVE_NODE" ) ).c_str(), ImVec2( buttonWidth, 25 ) ) )
                    {
                        Attorney::EditorPropertyWindow::saveNode( _parent, sgnNode );
                    }
                }
                ImGui::PopID();
            }

            //ToDo: Speed this up. Also, how do we handle adding stuff like RenderingComponents and creating materials and the like?
            const auto validComponentToAdd = [this, &crtSelections]( const ComponentType type ) -> bool
            {
                if ( type == ComponentType::COUNT )
                {
                    return false;
                }

                if ( type == ComponentType::SCRIPT )
                {
                    return true;
                }

                bool missing = false;
                for ( U8 i = 0u; i < crtSelections._selectionCount; ++i )
                {
                    const SceneGraphNode* sgn = node( crtSelections._selections[i] );
                    if ( sgn != nullptr && !( sgn->componentMask() & to_U32( type ) ) )
                    {
                        missing = true;
                        break;
                    }
                }

                return missing;
            };

            const Str<256> addLabel = ImGui::LocalisedIconLabel( ICON_FK_PLUS, LOCALE_TEXT( "EDITOR_PROP_ADD_COMPONENT" ) );
            ImGui::NewLine();
            ImGui::Separator();
            ImGui::NewLine();
            ImGui::SameLine( ImGui::GetWindowSize().x - ImGui::CalcTextSize( addLabel.c_str() ).x - ImGui::GetStyle().FramePadding.x * 2.f - 20.f );
            if ( ImGui::Button( addLabel.c_str() ) )
            {
                ImGui::OpenPopup( "COMP_SELECTION_GROUP" );
            }

            if ( ImGui::BeginPopup( "COMP_SELECTION_GROUP" ) )
            {
                for ( auto i = 1u; i < to_base( ComponentType::COUNT ) + 1; ++i )
                {
                    const U32 componentBit = 1 << i;
                    const ComponentType type = static_cast<ComponentType>(componentBit);
                    if ( type == ComponentType::COUNT || !validComponentToAdd( type ) )
                    {
                        continue;
                    }

                    if ( ImGui::Selectable( TypeUtil::ComponentTypeToString( type ) ) &&
                         Attorney::EditorGeneralWidget::addComponent( _context.editor(), crtSelections, type ) )
                    {
                        sceneChanged = true;
                    }
                }
                ImGui::EndPopup();
            }
        }
        else
        {
            ImGui::Separator();
            ImGui::TextUnformatted( LOCALE_TEXT( "EDITOR_PROP_SELECT_NODE_HINT" ) );
            ImGui::Separator();
        }

        Attorney::EditorPropertyWindow::lockSolutionExplorer( _parent, lockSolutionExplorer );

        if ( sceneChanged )
        {
            Attorney::EditorGeneralWidget::registerUnsavedSceneChanges( _context.editor() );
        }
    }

    const Selections& PropertyWindow::selections() const
    {
        Scene* activeScene = context().kernel().projectManager()->activeProject()->getActiveScene();
        return activeScene->getCurrentSelection();
    }

    SceneGraphNode* PropertyWindow::node( const I64 guid ) const
    {
        Scene* activeScene = context().kernel().projectManager()->activeProject()->getActiveScene();
        return activeScene->sceneGraph()->findNode( Attorney::EditorGeneralWidget::nodeCreator( _parent ).currentGUID( guid ) );
    }

    bool PropertyWindow::processField( EditorComponentField& field )
    {
        if ( field._labels == nullptr )
        {
            field._labels = Util::FieldLabels;
        }

        const auto printFieldName = [&field]()
        {
            ImGui::Text( "[%s]", field._name.c_str() );
        };
        bool ret = false;
        switch ( field._type )
        {
            case EditorComponentFieldType::SEPARATOR:
            {
                printFieldName();
                ImGui::Separator();
            }break;
            case EditorComponentFieldType::BUTTON:
            {
                if ( field._readOnly )
                {
                    ImGui::BeginDisabled();
                }
                if ( field._range.y - field._range.x > 1.0f )
                {
                    ret = ImGui::Button( field._name.c_str(), ImVec2( field._range.x, field._range.y ) );
                }
                else
                {
                    ret = ImGui::Button( field._name.c_str() );
                }
                if ( field._readOnly )
                {
                    ImGui::EndDisabled();
                }
            }break;
            case EditorComponentFieldType::TEXT_TYPE:
            {
                const Str<256> previous = field.get<Str<256>>();
                std::array<char, 256> value{};
                eastl::copy_n(previous.begin(), eastl::min(previous.size(), value.size() - 1u), value.begin());
                ImGui::BeginDisabled(field._readOnly);
                if (Util::InputText(field._name.c_str(), value.data(), 256, ImGuiInputTextFlags_EnterReturnsTrue))
                {
                    field.set(Str<256>{value.data()});
                    const Str<256> current = field.get<Str<256>>();
                    ret = previous != current;
                    if (ret)
                    {
                        Util::RegisterFieldUndo(_parent, field, field._name.c_str(), previous, current);
                    }
                }
                ImGui::EndDisabled();
            } break;
            case EditorComponentFieldType::SLIDER_TYPE:
            case EditorComponentFieldType::PUSH_TYPE:
            case EditorComponentFieldType::SWITCH_TYPE:
            {
                ImGui::PushItemWidth( ImGui::GetContentRegionAvail().x * 0.5f );
                {
                    ret = processBasicField( field );
                }ImGui::PopItemWidth();
            } break;
            case EditorComponentFieldType::DROPDOWN_TYPE:
            {
                if ( field._readOnly )
                {
                    ImGui::BeginDisabled();
                }

                printFieldName();
                const U32 entryStart = to_U32( field._range.offset );
                const U32 entryCount = to_U32( field._range.count );
                static UndoEntry<I32> typeUndo = {};
                if ( entryCount > 0u && entryStart <= entryCount )
                {
                    ImGui::PushID( field._name.c_str() );

                    const U32 crtMode = field.get<U32>();
                    ret = Util::BeginCombo( "", field.getDisplayName( crtMode ) );
                    if ( ret )
                    {
                        for ( U32 n = entryStart; n < entryCount; ++n )
                        {
                            const bool isSelected = crtMode == n;
                            if ( ImGui::Selectable( field.getDisplayName( n ), isSelected ) )
                            {
                                if ( field._onUndoRedo )
                                {
                                    Util::RegisterFieldUndo( _parent, field, field._name.c_str(), crtMode, n );
                                }
                                else
                                {
                                    typeUndo._type = PushConstantType::UINT;
                                    typeUndo._name = LOCALE_TEXT( "EDITOR_PROP_UNDO_DROPDOWN" );
                                    typeUndo._oldVal = crtMode;
                                    typeUndo._newVal = n;
                                    typeUndo._dataSetter = [&field]( const U32& data )
                                    {
                                        field.set( data );
                                    };
                                    _context.editor().registerUndoEntry( typeUndo );
                                }

                                field.set( n );
                                break;
                            }
                            if ( isSelected )
                            {
                                ImGui::SetItemDefaultFocus();
                            }
                        }
                        ImGui::EndCombo();
                    }
                    ImGui::PopID();
                }
                if ( field._readOnly )
                {
                    ImGui::EndDisabled();
                }
            }break;
            case EditorComponentFieldType::BOUNDING_BOX:
            {
                printFieldName();
                BoundingBox bb{};
                field.get<BoundingBox>( bb );

                F32* bbMin = bb._min._v;
                F32* bbMax = bb._max._v;
                float3 halfExtent = bb.getHalfExtent();
                float3 bbCenter = bb.getCenter();
                // Child undo must share the parent owner (component cleanup) and notify
                // under the parent field name (e.g. probe setBounds via onChangedCbk).
                const auto wireBoundingChild = [&field]( EditorComponentField& child )
                {
                    child._undoOwnerGUID = field._undoOwnerGUID;
                    if ( field._onUndoRedo )
                    {
                        child._onUndoRedo = [parentNotify = field._onUndoRedo, parentName = field._name]( [[maybe_unused]] const std::string_view )
                        {
                            parentNotify( parentName.c_str() );
                        };
                    }
                };
                {
                    EditorComponentField bbField = {};
                    bbField._name = LOCALE_TEXT( "EDITOR_PROP_BB_MIN" );
                    bbField._basicType = PushConstantType::VEC3;
                    bbField._type = EditorComponentFieldType::PUSH_TYPE;
                    bbField._readOnly = field._readOnly;
                    bbField._data = bbMin;
                    bbField._hexadecimal = field._hexadecimal;
                    bbField._dataSetter = [&field]( const void* val, [[maybe_unused]] void* user_data)
                    {
                        BoundingBox aabb{};
                        field.get<BoundingBox>( aabb );
                        aabb.setMin( *static_cast<const float3*>(val) );
                        field.set<BoundingBox>( aabb );
                    };
                    wireBoundingChild( bbField );
                    ret = processField( bbField ) || ret;
                }
                {
                    EditorComponentField bbField = {};
                    bbField._name = LOCALE_TEXT( "EDITOR_PROP_BB_MAX" );
                    bbField._basicType = PushConstantType::VEC3;
                    bbField._type = EditorComponentFieldType::PUSH_TYPE;
                    bbField._readOnly = field._readOnly;
                    bbField._data = bbMax;
                    bbField._hexadecimal = field._hexadecimal;
                    bbField._dataSetter = [&field]( const void* val, [[maybe_unused]] void* user_data)
                    {
                        BoundingBox aabb{};
                        field.get<BoundingBox>( aabb );
                        aabb.setMax( *static_cast<const float3*>(val) );
                        field.set<BoundingBox>( aabb );
                    };
                    wireBoundingChild( bbField );
                    ret = processField( bbField ) || ret;
                }
                {
                    EditorComponentField bbField = {};
                    bbField._name = LOCALE_TEXT( "EDITOR_PROP_BB_HALF_EXTENTS" );
                    bbField._basicType = PushConstantType::VEC3;
                    bbField._type = EditorComponentFieldType::PUSH_TYPE;
                    bbField._readOnly = true;
                    bbField._data = halfExtent;
                    bbField._hexadecimal = field._hexadecimal;
                    ret = processField( bbField ) || ret;
                }
                {
                    EditorComponentField bbField = {};
                    bbField._name = LOCALE_TEXT( "EDITOR_PROP_BB_CENTER" );
                    bbField._basicType = PushConstantType::VEC3;
                    bbField._type = EditorComponentFieldType::PUSH_TYPE;
                    bbField._readOnly = true;
                    bbField._data = bbCenter;
                    bbField._hexadecimal = field._hexadecimal;
                    ret = processField( bbField ) || ret;
                }
            }break;
            case EditorComponentFieldType::ORIENTED_BOUNDING_BOX:
            {
                printFieldName();
                OBB obb = {};
                field.get<OBB>( obb );
                float3 position = obb.position();
                float3 hExtents = obb.halfExtents();
                OBB::OBBAxis axis = obb.axis();
                {
                    EditorComponentField bbField = {};
                    bbField._name = LOCALE_TEXT( "EDITOR_PROP_BB_CENTER" );
                    bbField._basicType = PushConstantType::VEC3;
                    bbField._type = EditorComponentFieldType::PUSH_TYPE;
                    bbField._readOnly = true;
                    bbField._hexadecimal = field._hexadecimal;
                    bbField._data = position._v;
                    ret = processField( bbField ) || ret;
                }
                {
                    EditorComponentField bbField = {};
                    bbField._name = LOCALE_TEXT( "EDITOR_PROP_BB_HALF_EXTENTS" );
                    bbField._basicType = PushConstantType::VEC3;
                    bbField._type = EditorComponentFieldType::PUSH_TYPE;
                    bbField._readOnly = true;
                    bbField._hexadecimal = field._hexadecimal;
                    bbField._data = hExtents._v;
                    ret = processField( bbField ) || ret;
                }
                for ( U8 i = 0; i < 3; ++i )
                {
                    EditorComponentField bbField = {};
                    Util::StringFormatTo( bbField._name, LOCALE_TEXT( "EDITOR_PROP_OBB_AXIS" ), i );
                    bbField._basicType = PushConstantType::VEC3;
                    bbField._type = EditorComponentFieldType::PUSH_TYPE;
                    bbField._readOnly = true;
                    bbField._hexadecimal = field._hexadecimal;
                    bbField._data = axis[i]._v;
                    ret = processField( bbField ) || ret;
                }
            }break;
            case EditorComponentFieldType::BOUNDING_SPHERE:
            {
                printFieldName();

                BoundingSphere bs = {};
                field.get<BoundingSphere>( bs );
                F32* center = bs._sphere.center._v;
                F32& radius = bs._sphere.radius;
                const auto wireBoundingChild = [&field]( EditorComponentField& child )
                {
                    child._undoOwnerGUID = field._undoOwnerGUID;
                    if ( field._onUndoRedo )
                    {
                        child._onUndoRedo = [parentNotify = field._onUndoRedo, parentName = field._name]( [[maybe_unused]] const std::string_view )
                        {
                            parentNotify( parentName.c_str() );
                        };
                    }
                };
                {
                    EditorComponentField bbField = {};
                    bbField._name = LOCALE_TEXT( "EDITOR_PROP_BB_CENTER" );
                    bbField._basicType = PushConstantType::VEC3;
                    bbField._type = EditorComponentFieldType::PUSH_TYPE;
                    bbField._readOnly = field._readOnly;
                    bbField._hexadecimal = field._hexadecimal;
                    bbField._data = center;
                    bbField._dataSetter = [&field]( const void* c, [[maybe_unused]] void* user_data)
                    {
                        BoundingSphere bSphere = {};
                        field.get<BoundingSphere>( bSphere );
                        bSphere.setCenter( *static_cast<const float3*>(c) );
                        field.set<BoundingSphere>( bSphere );
                    };
                    wireBoundingChild( bbField );
                    ret = processField( bbField ) || ret;
                }
                {
                    EditorComponentField bbField = {};
                    bbField._name = LOCALE_TEXT( "EDITOR_PROP_BB_RADIUS" );
                    bbField._basicType = PushConstantType::FLOAT;
                    bbField._type = EditorComponentFieldType::PUSH_TYPE;
                    bbField._readOnly = field._readOnly;
                    bbField._hexadecimal = field._hexadecimal;
                    bbField._data = &radius;
                    bbField._dataSetter = [&field]( const void* r, [[maybe_unused]] void* user_data)
                    {
                        BoundingSphere bSphere = {};
                        field.get<BoundingSphere>( bSphere );
                        bSphere.setRadius( *static_cast<const F32*>(r) );
                        field.set<BoundingSphere>( bSphere );
                    };
                    wireBoundingChild( bbField );
                    ret = processField( bbField ) || ret;
                }
            }break;
            case EditorComponentFieldType::TRANSFORM:
            {
                DIVIDE_ASSERT( !field._dataSetter, "Need direct access to memory" );
                ret = processTransform( field.getPtr<TransformComponent>(), field._readOnly, field._hexadecimal );
            }break;

            case EditorComponentFieldType::MATERIAL: // drawMaterialCard needs the node
            default:
            case EditorComponentFieldType::COUNT: break;
        }

        if ( !skipAutoTooltip() && ImGui::IsItemHovered( ImGuiHoveredFlags_AllowWhenDisabled ) )
        {
            ImGui::SetTooltip( "%s", field._tooltip.empty() ? field._name.c_str() : field._tooltip.c_str() );
        }

        return ret;
    }

    bool PropertyWindow::processTransform( TransformComponent* transform, const bool readOnly, const bool hex )
    {
        if ( transform == nullptr )
        {
            return false;
        }

        DIVIDE_ASSERT(!hex, "PropertyWindow::processTransform error: Hex fields not supported!");

        Util::PushNarrowLabelWidth();
        bool ret = false;
        // Transforms are simulated values while playing
        const bool                playing           = !_parent.simulationPaused();
        const bool                transformReadOnly = readOnly || playing || transform->editorLockPosition();
        const bool                rotationReadOnly  = readOnly || playing || transform->editorLockRotation();
        const bool                scaleReadOnly     = readOnly || playing || transform->editorLockScale();
        const ImGuiInputTextFlags positionFlags =
            transformReadOnly ? ImGuiInputTextFlags_ReadOnly : ImGuiInputTextFlags_None;
        const ImGuiInputTextFlags rotationFlags =
            rotationReadOnly ? ImGuiInputTextFlags_ReadOnly : ImGuiInputTextFlags_None;
        const ImGuiInputTextFlags scaleFlags = scaleReadOnly ? ImGuiInputTextFlags_ReadOnly : ImGuiInputTextFlags_None;

        const TransformValues transformValues =
            Attorney::TransformComponentPropertyWindow::PendingLocalValues( *transform );
        float3 pos = transformValues._translation;
        vec3<Angle::DEGREES_F> rot = Angle::to_DEGREES( transformValues._orientation.getEuler() );
        float3 scale = transformValues._scale;

        const SceneGraphNode& node = *transform->parentSGN();
        const I64             undoOwnerGUID = transform->editorComponent().getGUID();
        const AuthoredTransform authoredBefore =
            Attorney::EditorPropertyWindow::GetAuthoredTransform( _parent, node );
        const auto commitEdit = [this, &node]( const U32 parts ) -> AuthoredTransform
        {
            Attorney::EditorPropertyWindow::OnNodeTransformEdited( _parent, node, parts );
            return Attorney::EditorPropertyWindow::GetAuthoredTransform( _parent, node );
        };

        const TransformComponent::ScalingMode scalingMode = transform->scalingMode();
        const U32  run       = Attorney::EditorPropertyWindow::SimulationRun( _parent );
        const auto editStart = [playing, run, &transformValues, &authoredBefore, scalingMode, undoOwnerGUID](
                                   const Util::DrawReturnValue& result ) -> const TransformEditStart*
        {
            // An edit can still be held when Play starts
            if ( playing )
            {
                g_transformEditStarts.clear();
                return nullptr;
            }

            return g_transformEditStarts.update( { authoredBefore, transformValues, run, scalingMode },
                                                 undoOwnerGUID,
                                                 result.activatedItem,
                                                 result.wasDeactivatedAfterEdit ? result.deactivatedItem : 0u,
                                                 result.wasReset );
        };

        const Util::DrawReturnValue positionResult =
            Util::DrawVec<F32, 3, true>( ImGuiDataType_Float, LOCALE_TEXT( "EDITOR_PROP_TRANSFORM_POSITION" ), pos._v, positionFlags );
        if ( positionResult.wasChanged )
        {
            ret = true;
            transform->setPosition( pos );
            commitEdit( to_base( TransformType::TRANSLATION ) );
        }
        if ( const TransformEditStart* start = editStart( positionResult ) )
        {
            const TransformUndoState<float3> before{ start->_authored, start->_values._translation, start->_simulationRun };
            const TransformUndoState<float3> after{ Attorney::EditorPropertyWindow::GetAuthoredTransform( _parent, node ), pos, run };
            RegisterTransformUndo<float3>( _parent,                                                   //editor
                                           LOCALE_TEXT( "EDITOR_PROP_UNDO_TRANSFORM_POS" ),           //name
                                           before,                                                    //oldVal
                                           after,                                                     //newVal
                                           undoOwnerGUID,                                             //ownerGUID
                                           [this, transform]( const TransformUndoState<float3>& val ) //dataSetter
                                           {
                                               const bool fromDefaults = !Attorney::EditorPropertyWindow::SimulationBaselineActive( _parent ) ||
                                                                         Attorney::EditorPropertyWindow::SimulationRun( _parent ) != val._simulationRun;
                                               transform->setPosition( fromDefaults ? val._authored._default._translation : val._value );
                                               Attorney::EditorPropertyWindow::OnNodeTransformRestored( _parent, *transform->parentSGN(), to_base( TransformType::TRANSLATION ), val._authored );
                                           } );
        }

        const Util::DrawReturnValue rotationResult =
            Util::DrawVec<F32, 3, true>( ImGuiDataType_Float, LOCALE_TEXT( "EDITOR_PROP_TRANSFORM_ROTATION" ), &rot.x.value, rotationFlags );
        if ( rotationResult.wasChanged )
        {
            ret = true;
            transform->setRotationEuler( rot );
            commitEdit( to_base( TransformType::ROTATION ) );
        }
        if ( const TransformEditStart* start = editStart( rotationResult ) )
        {
            const TransformUndoState<vec3<Angle::DEGREES_F>> before{ start->_authored, Angle::to_DEGREES( start->_values._orientation.getEuler() ), start->_simulationRun };
            const TransformUndoState<vec3<Angle::DEGREES_F>> after{ Attorney::EditorPropertyWindow::GetAuthoredTransform( _parent, node ), rot, run };
            RegisterTransformUndo<vec3<Angle::DEGREES_F>>( _parent,                                                                   //editor
                                                           LOCALE_TEXT( "EDITOR_PROP_UNDO_TRANSFORM_ROT" ),                           //name
                                                           before,                                                                    //oldVal
                                                           after,                                                                     //newVal
                                                           undoOwnerGUID,                                                             //ownerGUID
                                                           [this, transform]( const TransformUndoState<vec3<Angle::DEGREES_F>>& val ) //dataSetter
                                                           {
                                                               const bool fromDefaults = !Attorney::EditorPropertyWindow::SimulationBaselineActive( _parent ) ||
                                                                                         Attorney::EditorPropertyWindow::SimulationRun( _parent ) != val._simulationRun;
                                                               transform->setRotationEuler( fromDefaults ? Angle::to_DEGREES( val._authored._default._orientation.getEuler() ) : val._value );
                                                               Attorney::EditorPropertyWindow::OnNodeTransformRestored( _parent, *transform->parentSGN(), to_base( TransformType::ROTATION ), val._authored );
                                                           } );
        }

        bool nonUniformScalingEnabled = scalingMode != TransformComponent::ScalingMode::UNIFORM;

        Util::DrawReturnValue scaleResult;
        if ( nonUniformScalingEnabled )
        {
            scaleResult = Util::DrawVec<F32, 3, true>( ImGuiDataType_Float, LOCALE_TEXT( "EDITOR_PROP_TRANSFORM_SCALE" ), scale._v, scaleFlags, 1.f );
        }
        else
        {
            scaleResult = Util::DrawVec<F32, 1, true>( ImGuiDataType_Float, LOCALE_TEXT( "EDITOR_PROP_TRANSFORM_SCALE" ), scale._v, scaleFlags, 1.f );
            if ( scaleResult.wasChanged )
            {
                scale.z = scale.y = scale.x;
            }
        }

        if ( scaleResult.wasChanged )
        {
            ret = true;
            // Scale is tricky as it may invalidate everything if it's set wrong!
            for ( U8 i = 0; i < 3; ++i )
            {
                scale[i] = std::max( EPSILON_F32, scale[i] );
            }
            transform->setScale( scale );
            commitEdit( to_base( TransformType::SCALE ) );
        }
        if ( const TransformEditStart* start = editStart( scaleResult ) )
        {
            // A uniform node can still hold unequal axes after "Non-uniform scaling" is unticked, and setScale would
            // pick the mode from those axes on replay, so undo and redo restore the captured mode with the vector.
            const TransformUndoState<ScaleUndoState> before{ start->_authored, ScaleUndoState{ start->_values._scale, start->_scalingMode }, start->_simulationRun };
            const TransformUndoState<ScaleUndoState> after{ Attorney::EditorPropertyWindow::GetAuthoredTransform( _parent, node ), ScaleUndoState{ Attorney::TransformComponentPropertyWindow::PendingLocalValues( *transform )._scale, transform->scalingMode() }, run };
            RegisterTransformUndo<ScaleUndoState>( _parent,                                                           //editor
                                                   LOCALE_TEXT( "EDITOR_PROP_UNDO_TRANSFORM_SCALE" ),                 //name
                                                   before,                                                            //oldVal
                                                   after,                                                             //newVal
                                                   undoOwnerGUID,                                                     //ownerGUID
                                                   [this, transform]( const TransformUndoState<ScaleUndoState>& val ) //dataSetter
                                                   {
                                                       const bool fromDefaults = !Attorney::EditorPropertyWindow::SimulationBaselineActive( _parent ) ||
                                                                                 Attorney::EditorPropertyWindow::SimulationRun( _parent ) != val._simulationRun;
                                                       // Non-uniform mode stores every axis as captured
                                                       transform->scalingMode( TransformComponent::ScalingMode::NON_UNIFORM );
                                                       transform->setScale( fromDefaults ? val._authored._default._scale : val._value._scale );
                                                       transform->scalingMode( val._value._mode );
                                                       Attorney::EditorPropertyWindow::OnNodeTransformRestored( _parent, *transform->parentSGN(), to_base( TransformType::SCALE ), val._authored );
                                                   } );
        }

        ImGui::BeginDisabled( scaleReadOnly );
        if ( ImGui::Checkbox( LOCALE_TEXT( "EDITOR_PROP_NON_UNIFORM_SCALING" ), &nonUniformScalingEnabled ) )
        {
            const TransformComponent::ScalingMode newMode = nonUniformScalingEnabled ? TransformComponent::ScalingMode::NON_UNIFORM : TransformComponent::ScalingMode::UNIFORM;
            // Keyboard activation reports a checkbox toggle on key-down while the item stays active, so RegisterUndo's
            // IsItemDeactivatedAfterEdit path would drop it; both mode checkboxes record their change directly.
            UndoEntry<U32> undo = {};
            undo._type = PushConstantType::UINT;
            undo._name = LOCALE_TEXT( "EDITOR_PROP_NON_UNIFORM_SCALING" );
            undo._ownerGUID     = undoOwnerGUID;
            undo._oldVal = to_U32( scalingMode );
            undo._newVal = to_U32( newMode );
            undo._dataSetter = [transform]( const U32& mode )
            {
                transform->scalingMode( static_cast<TransformComponent::ScalingMode>(mode) );
            };
            _parent.registerUndoEntry( undo );

            transform->scalingMode( newMode );
            ret = true;
        }
        if ( ImGui::IsItemHovered() )
        {
            ImGui::SetTooltip( "%s", LOCALE_TEXT( "EDITOR_PROP_NON_UNIFORM_SCALING_TIP" ) );
            skipAutoTooltip( true );
        }

        ImGui::EndDisabled();

        ImGui::BeginDisabled( rotationReadOnly );
        const TransformComponent::RotationMode rotationMode = transform->rotationMode();
        bool parentRelativeRotations = rotationMode == TransformComponent::RotationMode::RELATIVE_TO_PARENT;
        if (ImGui::Checkbox( LOCALE_TEXT( "EDITOR_PROP_PARENT_RELATIVE_ROT" ), &parentRelativeRotations))
        {
            const TransformComponent::RotationMode newMode = parentRelativeRotations ? TransformComponent::RotationMode::RELATIVE_TO_PARENT : TransformComponent::RotationMode::LOCAL;
            UndoEntry<U32> undo = {};
            undo._type = PushConstantType::UINT;
            undo._name = LOCALE_TEXT( "EDITOR_PROP_PARENT_RELATIVE_ROT" );
            undo._ownerGUID     = undoOwnerGUID;
            undo._oldVal = to_U32( rotationMode );
            undo._newVal = to_U32( newMode );
            undo._dataSetter = [transform]( const U32& mode )
            {
                transform->rotationMode( static_cast<TransformComponent::RotationMode>(mode) );
            };
            _parent.registerUndoEntry( undo );

            transform->rotationMode( newMode );
            ret = true;
        }
        if (ImGui::IsItemHovered())
        {
            ImGui::SetTooltip( "%s", LOCALE_TEXT( "EDITOR_PROP_PARENT_RELATIVE_ROT_TIP" ) );
            skipAutoTooltip(true);
        }

        ImGui::EndDisabled();

        ImGui::BeginDisabled( transformReadOnly || rotationReadOnly || scaleReadOnly );
        if ( ImGui::Button( ImGui::LocalisedIconLabel( ICON_FK_UNDO, LOCALE_TEXT( "EDITOR_PROP_RESET_BTN" ) ).c_str(), ImVec2( 90.f, 20 ) ) )
        {
            transform->reset();
            const AuthoredTransform authoredAfter = commitEdit( to_base( TransformType::ALL ) );
            const TransformUndoState<TransformValues> before{ authoredBefore, transformValues, run };
            const TransformUndoState<TransformValues> after{ authoredAfter, Attorney::TransformComponentPropertyWindow::PendingLocalValues( *transform ), run };
            RegisterTransformUndo<TransformValues>( _parent,                                                            //editor
                                                    LOCALE_TEXT( "EDITOR_PROP_UNDO_TRANSFORM_RESET" ),                  //name
                                                    before,                                                             //oldVal
                                                    after,                                                              //newVal
                                                    undoOwnerGUID,                                                      //ownerGUID
                                                    [this, transform]( const TransformUndoState<TransformValues>& val ) //dataSetter
                                                    {
                                                        const bool fromDefaults = !Attorney::EditorPropertyWindow::SimulationBaselineActive( _parent ) ||
                                                                                  Attorney::EditorPropertyWindow::SimulationRun( _parent ) != val._simulationRun;
                                                        transform->setTransform( fromDefaults ? val._authored._default : val._value );
                                                        Attorney::EditorPropertyWindow::OnNodeTransformRestored( _parent, *transform->parentSGN(), to_base( TransformType::ALL ), val._authored );
                                                    } );
            ret = true;
        }
        ImGui::EndDisabled();
        Util::PopNarrowLabelWidth();
        return ret;
    }

    void PropertyWindow::drawMaterialCard( const SceneGraphNode& node, Material& material )
    {
        MaterialWindow& materialWindow = *Attorney::EditorPropertyWindow::materialWindow( _parent );
        auto look = materialWindow.savedLook( *node.get<RenderingComponent>() ); // "Receives Shadows" next to this card changes the material
        DIVIDE_UNUSED( look );

        ImGui::Text( LOCALE_TEXT( "EDITOR_PROP_MATERIAL_LABEL" ), MaterialWindow::ShadingName( material ) );
        if ( ImGui::Button( ImGui::LocalisedIconLabel( ICON_FK_PAINT_BRUSH, LOCALE_TEXT( "EDITOR_PROP_EDIT_MATERIAL" ) ).c_str(), ImVec2( -FLT_MIN, 0.f ) ) )
        {
            materialWindow.editMaterial( node.getGUID() );
        }
        if ( ImGui::IsItemHovered() )
        {
            ImGui::SetTooltip( LOCALE_TEXT( "EDITOR_PROP_EDIT_MATERIAL_TIP" ), material.resourceName().c_str() );
        }
        DrawDebugViewList( _context.gfx().materialDebugFlag(), material );
    }

    bool PropertyWindow::processBasicField( EditorComponentField& field )
    {
        const bool isSlider = field._type == EditorComponentFieldType::SLIDER_TYPE &&
                              field._basicType != PushConstantType::BOOL &&
                              !field.isMatrix();

        const ImGuiInputTextFlags flags = Util::GetDefaultFlagsForField(field);

        const char* name = field._name.c_str();

        ImGui::PushID( name );
        Util::PushTooltip( field._tooltip.c_str() );

        const F32 step = field._step;
        bool ret = false;
        switch ( field._basicType )
        {
            case PushConstantType::BOOL:
            {
                if ( field._readOnly )
                {
                    ImGui::BeginDisabled();
                }

                ImFont* boldFont = ImGui::GetIO().Fonts->Fonts[1];

                bool val = field.get<bool>();
                if ( field._type == EditorComponentFieldType::SWITCH_TYPE )
                {
                    ret = ImGui::ToggleButton( "", &val );
                }
                else
                {
                    ret = ImGui::Checkbox( "", &val );
                }
                ImGui::SameLine();
                ImGui::PushFont( boldFont, 0.f );
                ImGui::TextUnformatted( name );
                ImGui::PopFont();
                if ( ImGui::IsItemHovered( ImGuiHoveredFlags_AllowWhenDisabled ) )
                {
                    if ( Util::IsPushedTooltip() )
                    {
                        ImGui::SetTooltip( "%s", Util::PushedToolTip() );
                    }
                    else
                    {
                        ImGui::SetTooltip( "%s", name );
                    }
                    skipAutoTooltip( true );
                }

                if ( ret && !field._readOnly )
                {
                    if ( field._onUndoRedo )
                    {
                        Util::RegisterFieldUndo( _parent, field, name, !val, val );
                    }
                    else
                    {
                        RegisterUndo<bool, false>( _parent, PushConstantType::BOOL, !val, val, name, [&field]( const bool& oldVal )
                                                   {
                                                       field.set( oldVal );
                                                   } );
                    }
                    field.set<bool>( val );
                }
                if ( field._readOnly )
                {
                    ImGui::EndDisabled();
                }
            }break;
            case PushConstantType::INT:
            {
                switch ( field._basicTypeSize )
                {
                    case PushConstantSize::QWORD: ret = Util::inputOrSlider<I64, I64, 1>( _parent, isSlider, name, step, ImGuiDataType_S64, field, flags, field._format ); break;
                    case PushConstantSize::DWORD: ret = Util::inputOrSlider<I32, I32, 1>( _parent, isSlider, name, step, ImGuiDataType_S32, field, flags, field._format ); break;
                    case PushConstantSize::WORD:  ret = Util::inputOrSlider<I16, I16, 1>( _parent, isSlider, name, step, ImGuiDataType_S16, field, flags, field._format ); break;
                    case PushConstantSize::BYTE:  ret = Util::inputOrSlider<I8,  I8,  1>( _parent, isSlider, name, step, ImGuiDataType_S8,  field, flags, field._format ); break;
                    case PushConstantSize::COUNT:
                    default:                      DIVIDE_UNEXPECTED_CALL();
                }
            }break;
            case PushConstantType::UINT:
            {
                switch ( field._basicTypeSize )
                {
                    case PushConstantSize::QWORD: ret = Util::inputOrSlider<U64, U64, 1>( _parent, isSlider, name, step, ImGuiDataType_U64, field, flags, field._format ); break;
                    case PushConstantSize::DWORD: ret = Util::inputOrSlider<U32, U32, 1>( _parent, isSlider, name, step, ImGuiDataType_U32, field, flags, field._format ); break;
                    case PushConstantSize::WORD:  ret = Util::inputOrSlider<U16, U16, 1>( _parent, isSlider, name, step, ImGuiDataType_U16, field, flags, field._format ); break;
                    case PushConstantSize::BYTE:  ret = Util::inputOrSlider<U8,  U8,  1>( _parent, isSlider, name, step, ImGuiDataType_U8,  field, flags, field._format ); break;
                    case PushConstantSize::COUNT:
                    default:                      DIVIDE_UNEXPECTED_CALL();
                }
            }break;
            case PushConstantType::DOUBLE:
            {
                ret = Util::inputOrSlider<D64, D64, 1>( _parent, isSlider, name, step, ImGuiDataType_Double, field, flags, field._format );
            }break;
            case PushConstantType::FLOAT:
            {
                ret = Util::inputOrSlider<F32, F32, 1>( _parent, isSlider, name, step, ImGuiDataType_Float, field, flags, field._format );
            }break;
            case PushConstantType::IVEC2:
            {
                switch ( field._basicTypeSize )
                {
                    case PushConstantSize::QWORD: ret = Util::inputOrSlider<vec2<I64>, I64, 2>( _parent, isSlider, name, step, ImGuiDataType_S64, field, flags, field._format ); break;
                    case PushConstantSize::DWORD: ret = Util::inputOrSlider<int2,      I32, 2>( _parent, isSlider, name, step, ImGuiDataType_S32, field, flags, field._format ); break;
                    case PushConstantSize::WORD:  ret = Util::inputOrSlider<vec2<I16>, I16, 2>( _parent, isSlider, name, step, ImGuiDataType_S16, field, flags, field._format ); break;
                    case PushConstantSize::BYTE:  ret = Util::inputOrSlider<vec2<I8>,  I8,  2>( _parent, isSlider, name, step, ImGuiDataType_S8,  field, flags, field._format ); break;
                    case PushConstantSize::COUNT:
                    default:                      DIVIDE_UNEXPECTED_CALL();
                }
            }break;
            case PushConstantType::IVEC3:
            {
                switch ( field._basicTypeSize )
                {
                    case PushConstantSize::QWORD: ret = Util::inputOrSlider<vec3<I64>, I64, 3>( _parent, isSlider, name, step, ImGuiDataType_S64, field, flags, field._format ); break;
                    case PushConstantSize::DWORD: ret = Util::inputOrSlider<vec3<I32>, I32, 3>( _parent, isSlider, name, step, ImGuiDataType_S32, field, flags, field._format ); break;
                    case PushConstantSize::WORD:  ret = Util::inputOrSlider<vec3<I16>, I16, 3>( _parent, isSlider, name, step, ImGuiDataType_S16, field, flags, field._format ); break;
                    case PushConstantSize::BYTE:  ret = Util::inputOrSlider<vec3<I8>,  I8,  3>( _parent, isSlider, name, step, ImGuiDataType_S8,  field, flags, field._format ); break;
                    case PushConstantSize::COUNT:
                    default:                      DIVIDE_UNEXPECTED_CALL();
                }
            }break;
            case PushConstantType::IVEC4:
            {
                switch ( field._basicTypeSize )
                {
                    case PushConstantSize::QWORD: ret = Util::inputOrSlider<vec4<I64>, I64, 4>( _parent, isSlider, name, step, ImGuiDataType_S64, field, flags, field._format ); break;
                    case PushConstantSize::DWORD: ret = Util::inputOrSlider<int4,      I32, 4>( _parent, isSlider, name, step, ImGuiDataType_S32, field, flags, field._format ); break;
                    case PushConstantSize::WORD:  ret = Util::inputOrSlider<vec4<I16>, I16, 4>( _parent, isSlider, name, step, ImGuiDataType_S16, field, flags, field._format ); break;
                    case PushConstantSize::BYTE:  ret = Util::inputOrSlider<vec4<I8>,  I8,  4>( _parent, isSlider, name, step, ImGuiDataType_S8,  field, flags, field._format ); break;
                    case PushConstantSize::COUNT:
                    default:                      DIVIDE_UNEXPECTED_CALL();
                }
            }break;
            case PushConstantType::UVEC2:
            {
                switch ( field._basicTypeSize )
                {
                    case PushConstantSize::QWORD: ret = Util::inputOrSlider<vec2<U64>, U64, 2>( _parent, isSlider, name, step, ImGuiDataType_U64, field, flags, field._format ); break;
                    case PushConstantSize::DWORD: ret = Util::inputOrSlider<uint2,     U32, 2>( _parent, isSlider, name, step, ImGuiDataType_U32, field, flags, field._format ); break;
                    case PushConstantSize::WORD:  ret = Util::inputOrSlider<vec2<U16>, U16, 2>( _parent, isSlider, name, step, ImGuiDataType_U16, field, flags, field._format ); break;
                    case PushConstantSize::BYTE:  ret = Util::inputOrSlider<vec2<U8>,  U8,  2>( _parent, isSlider, name, step, ImGuiDataType_U8,  field, flags, field._format ); break;
                    case PushConstantSize::COUNT:
                    default:                      DIVIDE_UNEXPECTED_CALL();
                }
            }break;
            case PushConstantType::UVEC3:
            {
                switch ( field._basicTypeSize )
                {
                    case PushConstantSize::QWORD: ret = Util::inputOrSlider<vec3<U64>, U64, 3>( _parent, isSlider, name, step, ImGuiDataType_U64, field, flags, field._format ); break;
                    case PushConstantSize::DWORD: ret = Util::inputOrSlider<uint3,     U32, 3>( _parent, isSlider, name, step, ImGuiDataType_U32, field, flags, field._format ); break;
                    case PushConstantSize::WORD:  ret = Util::inputOrSlider<vec3<U16>, U16, 3>( _parent, isSlider, name, step, ImGuiDataType_U16, field, flags, field._format ); break;
                    case PushConstantSize::BYTE:  ret = Util::inputOrSlider<vec3<U8>,  U8,  3>( _parent, isSlider, name, step, ImGuiDataType_U8,  field, flags, field._format ); break;
                    case PushConstantSize::COUNT:
                    default:                      DIVIDE_UNEXPECTED_CALL();
                }
            }break;
            case PushConstantType::UVEC4:
            {
                switch ( field._basicTypeSize )
                {
                    case PushConstantSize::QWORD: ret = Util::inputOrSlider<vec4<U64>, U64, 4>( _parent, isSlider, name, step, ImGuiDataType_U64, field, flags, field._format ); break;
                    case PushConstantSize::DWORD: ret = Util::inputOrSlider<uint4,     U32, 4>( _parent, isSlider, name, step, ImGuiDataType_U32, field, flags, field._format ); break;
                    case PushConstantSize::WORD:  ret = Util::inputOrSlider<vec4<U16>, U16, 4>( _parent, isSlider, name, step, ImGuiDataType_U16, field, flags, field._format ); break;
                    case PushConstantSize::BYTE:  ret = Util::inputOrSlider<vec4<U8>,  U8,  4>( _parent, isSlider, name, step, ImGuiDataType_U8,  field, flags, field._format ); break;
                    case PushConstantSize::COUNT:
                    default:                      DIVIDE_UNEXPECTED_CALL();
                }
            }break;
            case PushConstantType::VEC2:
            {
                ret = Util::inputOrSlider<float2, F32, 2>( _parent, isSlider, name, step, ImGuiDataType_Float, field, flags, field._format );
            }break;
            case PushConstantType::VEC3:
            {
                ret = Util::inputOrSlider<float3, F32, 3>( _parent, isSlider, name, step, ImGuiDataType_Float, field, flags, field._format );
            }break;
            case PushConstantType::VEC4:
            {
                ret = Util::inputOrSlider<float4, F32, 4>( _parent, isSlider, name, step, ImGuiDataType_Float, field, flags, field._format );
            }break;
            case PushConstantType::DVEC2:
            {
                ret = Util::inputOrSlider<vec2<D64>, D64, 2>( _parent, isSlider, name, step, ImGuiDataType_Double, field, flags, field._format );
            }break;
            case PushConstantType::DVEC3:
            {
                ret = Util::inputOrSlider<vec3<D64>, D64, 3>( _parent, isSlider, name, step, ImGuiDataType_Double, field, flags, field._format );
            }break;
            case PushConstantType::DVEC4:
            {
                ret = Util::inputOrSlider<vec4<D64>, D64, 4>( _parent, isSlider, name, step, ImGuiDataType_Double, field, flags, field._format );
            }break;
            case PushConstantType::IMAT2:
            {
                switch ( field._basicTypeSize )
                {
                    case PushConstantSize::QWORD: ret = Util::inputMatrix<mat2<I64>, 2>( _parent, name, step, ImGuiDataType_S64, field, flags, field._format ); break;
                    case PushConstantSize::DWORD: ret = Util::inputMatrix<mat2<I32>, 2>( _parent, name, step, ImGuiDataType_S32, field, flags, field._format ); break;
                    case PushConstantSize::WORD:  ret = Util::inputMatrix<mat2<I16>, 2>( _parent, name, step, ImGuiDataType_S16, field, flags, field._format ); break;
                    case PushConstantSize::BYTE:  ret = Util::inputMatrix<mat2<I8>,  2>( _parent, name, step, ImGuiDataType_S8,  field, flags, field._format ); break;
                    case PushConstantSize::COUNT:
                    default:                      DIVIDE_UNEXPECTED_CALL();
                }
            }break;
            case PushConstantType::IMAT3:
            {
                switch ( field._basicTypeSize )
                {
                    case PushConstantSize::QWORD: ret = Util::inputMatrix<mat3<I64>, 3>( _parent, name, step, ImGuiDataType_S64, field, flags, field._format ); break;
                    case PushConstantSize::DWORD: ret = Util::inputMatrix<mat3<I32>, 3>( _parent, name, step, ImGuiDataType_S32, field, flags, field._format ); break;
                    case PushConstantSize::WORD:  ret = Util::inputMatrix<mat3<I16>, 3>( _parent, name, step, ImGuiDataType_S16, field, flags, field._format ); break;
                    case PushConstantSize::BYTE:  ret = Util::inputMatrix<mat3<I8>,  3>( _parent, name, step, ImGuiDataType_S8,  field, flags, field._format ); break;
                    case PushConstantSize::COUNT:
                    default:                      DIVIDE_UNEXPECTED_CALL();
                }
                ImGui::Separator();
            }break;
            case PushConstantType::IMAT4:
            {
                switch ( field._basicTypeSize )
                {
                    case PushConstantSize::QWORD: ret = Util::inputMatrix<mat4<I64>, 4>( _parent, name, step, ImGuiDataType_S64, field, flags, field._format ); break;
                    case PushConstantSize::DWORD: ret = Util::inputMatrix<mat4<I32>, 4>( _parent, name, step, ImGuiDataType_S32, field, flags, field._format ); break;
                    case PushConstantSize::WORD:  ret = Util::inputMatrix<mat4<I16>, 4>( _parent, name, step, ImGuiDataType_S16, field, flags, field._format ); break;
                    case PushConstantSize::BYTE:  ret = Util::inputMatrix<mat4<I8>,  4>( _parent, name, step, ImGuiDataType_S8,  field, flags, field._format ); break;
                    case PushConstantSize::COUNT:
                    default:                      DIVIDE_UNEXPECTED_CALL();
                }
                ImGui::Separator();
            }break;
            case PushConstantType::UMAT2:
            {
                switch ( field._basicTypeSize )
                {
                    case PushConstantSize::QWORD: ret = Util::inputMatrix<mat2<U64>, 2>( _parent, name, step, ImGuiDataType_U64, field, flags, field._format ); break;
                    case PushConstantSize::DWORD: ret = Util::inputMatrix<mat2<U32>, 2>( _parent, name, step, ImGuiDataType_U32, field, flags, field._format ); break;
                    case PushConstantSize::WORD:  ret = Util::inputMatrix<mat2<U16>, 2>( _parent, name, step, ImGuiDataType_U16, field, flags, field._format ); break;
                    case PushConstantSize::BYTE:  ret = Util::inputMatrix<mat2<U8>,  2>( _parent, name, step, ImGuiDataType_U8,  field, flags, field._format ); break;
                    case PushConstantSize::COUNT:
                    default:                      DIVIDE_UNEXPECTED_CALL();
                }
            }break;
            case PushConstantType::UMAT3:
            {
                switch ( field._basicTypeSize )
                {
                    case PushConstantSize::QWORD: ret = Util::inputMatrix<mat3<U64>, 3>( _parent, name, step, ImGuiDataType_U64, field, flags, field._format ); break;
                    case PushConstantSize::DWORD: ret = Util::inputMatrix<mat3<U32>, 3>( _parent, name, step, ImGuiDataType_U32, field, flags, field._format ); break;
                    case PushConstantSize::WORD:  ret = Util::inputMatrix<mat3<U16>, 3>( _parent, name, step, ImGuiDataType_U16, field, flags, field._format ); break;
                    case PushConstantSize::BYTE:  ret = Util::inputMatrix<mat3<U8>,  3>( _parent, name, step, ImGuiDataType_U8,  field, flags, field._format ); break;
                    case PushConstantSize::COUNT:
                    default:                      DIVIDE_UNEXPECTED_CALL();
                }
            }break;
            case PushConstantType::UMAT4:
            {
                switch ( field._basicTypeSize )
                {
                    case PushConstantSize::QWORD: ret = Util::inputMatrix<mat4<U64>, 4>( _parent, name, step, ImGuiDataType_U64, field, flags, field._format ); break;
                    case PushConstantSize::DWORD: ret = Util::inputMatrix<mat4<U32>, 4>( _parent, name, step, ImGuiDataType_U32, field, flags, field._format ); break;
                    case PushConstantSize::WORD:  ret = Util::inputMatrix<mat4<U16>, 4>( _parent, name, step, ImGuiDataType_U16, field, flags, field._format ); break;
                    case PushConstantSize::BYTE:  ret = Util::inputMatrix<mat4<U8>,  4>( _parent, name, step, ImGuiDataType_U8,  field, flags, field._format ); break;
                    case PushConstantSize::COUNT:
                    default:                      DIVIDE_UNEXPECTED_CALL();
                }
            }break;
            case PushConstantType::MAT2:
            {
                ret = Util::inputMatrix<mat2<F32>, 2>( _parent, name, step, ImGuiDataType_Float, field, flags, field._format );
            }break;
            case PushConstantType::MAT3:
            {
                ret = Util::inputMatrix<mat3<F32>, 3>( _parent, name, step, ImGuiDataType_Float, field, flags, field._format );
            }break;
            case PushConstantType::MAT4:
            {
                ret = Util::inputMatrix<mat4<F32>, 4>( _parent, name, step, ImGuiDataType_Float, field, flags, field._format );
            }break;
            case PushConstantType::DMAT2:
            {
                ret = Util::inputMatrix<mat2<D64>, 2>( _parent, name, step, ImGuiDataType_Double, field, flags, field._format );
            }break;
            case PushConstantType::DMAT3:
            {
                ret = Util::inputMatrix<mat3<D64>, 3>( _parent, name, step, ImGuiDataType_Double, field, flags, field._format );
            }break;
            case PushConstantType::DMAT4:
            {
                ret = Util::inputMatrix<mat4<D64>, 4>( _parent, name, step, ImGuiDataType_Double, field, flags, field._format );
            }break;
            case PushConstantType::FCOLOUR3:
            {
                ret = Util::colourInput3( _parent, field );
            }break;
            case PushConstantType::FCOLOUR4:
            {
                ret = Util::colourInput4( _parent, field );
            }break;
            default:
            case PushConstantType::COUNT:
            {
                ImGui::TextUnformatted( name );
            }break;
        }
        Util::PopTooltip();
        ImGui::PopID();

        return ret;
    }

    string PropertyWindow::name() const
    {
        const Selections& nodes = selections();
        if ( nodes._selectionCount == 0 )
        {
            return DockedWindow::name();
        }

        if ( nodes._selectionCount == 1 )
        {
            return node( nodes._selections[0] )->name().c_str();
        }

        return Util::StringFormat( "{}, {}, ...", node( nodes._selections[0] )->name().c_str(), node( nodes._selections[1] )->name().c_str() );
    }
} //namespace Divide

DISABLE_MSVC_WARNING_POP()
