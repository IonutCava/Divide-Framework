// Copyright (c) 2026 DIVIDE-Studio
// Copyright (c) 2009-2026 Ionut Cava

#include "Editor/Headers/UndoManager.h"
#include "Editor/Headers/Utils.h"
#include "Headers/PropertyWindow.h"
#include "Headers/PropertyWindowEdits.h"
#include "Headers/RenderStateUndo.h"

#include "Core/Headers/Kernel.h"
#include "Core/Headers/PlatformContext.h"
#include "Core/Resources/Headers/ResourceCache.h"

#include "Editor/Headers/Editor.h"
#include "Editor/Headers/FieldEditStarts.h"
#include "Geometry/Material/Headers/Material.h"
#include "Graphs/Headers/SceneNode.h"
#include "Graphs/Headers/SceneGraph.h"
#include "Graphs/Headers/SceneGraphNode.h"
#include "Managers/Headers/ProjectManager.h"
#include "Platform/File/Headers/FileManagement.h"
#include "Platform/Video/Headers/GFXDevice.h"
#include "Platform/Video/Headers/RenderStateBlock.h"
#include "Platform/Video/Shaders/Headers/ShaderProgram.h"
#include "Rendering/Camera/Headers/Camera.h"

#include "ECS/Components/Headers/DirectionalLightComponent.h"
#include "ECS/Components/Headers/EnvironmentProbeComponent.h"
#include "ECS/Components/Headers/PointLightComponent.h"
#include "ECS/Components/Headers/SpotLightComponent.h"
#include "ECS/Components/Headers/TransformComponent.h"

#include "Core/Math/BoundingVolumes/Headers/BoundingSphere.h"
#include "Core/Math/BoundingVolumes/Headers/OBB.h"
#include "Editor/Widgets/Headers/ImGuiExtensions.h"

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
            TransformValues _defaults;
            T               _value;
            U32             _simulationRun{ 0u };
        };

        template <typename T>
        [[nodiscard]] bool SameTransformUndo( const TransformUndoState<T>& lhs,
                                              const TransformUndoState<T>& rhs ) noexcept
        {
            return lhs._defaults == rhs._defaults && lhs._value == rhs._value;
        }

        struct TransformEditStart
        {
            TransformValues                 _values;
            TransformValues                 _defaults;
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

        bool IsRequiredComponentType( SceneGraphNode* selection, const ComponentType componentType )
        {
            if ( selection != nullptr )
            {
                return selection->getNode().requiredComponentMask() & to_U32( componentType );
            }

            return false;
        }

        template<typename Pred>
        void ApplyToMaterials( const Material& baseMaterial, Material* instanceRoot, Pred&& predicate )
        {
            if ( instanceRoot != nullptr )
            {
                predicate( baseMaterial, instanceRoot );

                instanceRoot->lockInstancesForRead();
                const auto& instances = instanceRoot->getInstancesLocked();
                for ( Handle<Material> mat : instances )
                {
                    ApplyToMaterials( baseMaterial, Get(mat), predicate );
                }
                instanceRoot->unlockInstancesForRead();
            }
        }

        template<typename Pred>
        [[nodiscard]] bool ApplyAllButton( I32& id, const bool readOnly, const Material& material, Pred&& predicate )
        {
            bool applied = false;
            ImGui::SameLine( ImGui::GetContentRegionAvail().x - 40 );
            ImGui::PushID( 4321234 + id++ );
            if ( readOnly )
            {
                ImGui::BeginDisabled();
            }
            if ( ImGui::SmallButton( "A" ) )
            {
                ApplyToMaterials( material, Get(material.baseMaterial()), MOV( predicate ) );
                applied = true;
            }
            if ( ImGui::IsItemHovered( ImGuiHoveredFlags_AllowWhenDisabled ) )
            {
                ImGui::SetTooltip( "Apply to all instances" );
            }
            if ( readOnly )
            {
                ImGui::EndDisabled();
            }
            ImGui::PopID();
            return applied;
        }

        bool PreviewTextureButton( I32& id, const Handle<Texture> tex, const bool readOnly )
        {
            bool ret = false;
            ImGui::SameLine( ImGui::GetContentRegionAvail().x - 15 );
            ImGui::PushID( 4321234 + id++ );
            if ( readOnly )
            {
                ImGui::BeginDisabled();
            }
            if ( ImGui::SmallButton( "T" ) )
            {
                ret = true;
            }
            if ( tex != INVALID_HANDLE<Texture> && ImGui::IsItemHovered( ImGuiHoveredFlags_AllowWhenDisabled ) )
            {
                ImGui::SetTooltip( Util::StringFormat( "Preview texture : {}", Get(tex)->assetName()).c_str() );
            }
            if ( readOnly )
            {
                ImGui::EndDisabled();
            }
            ImGui::PopID();
            return ret;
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
            ImGui::LabelText( "", "Camera Mode: [ %s ]", modeStr );
            ImGui::PopID();

            ImGui::Separator();
            Util::PushNarrowLabelWidth();
            {
                constexpr const char* CamMoveLabels[] = {
                       "R", "U", "F"
                };


                float3 eye = cam->snapshot()._eye;
                EditorComponentField camField = {};
                camField._name = "Eye";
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
                camField._name = "Euler";
                camField._labels = CamRotateLabels;
                camField._tooltip = "Change camera orientation using euler angles( degrees).\nP = Pitch, Y = Yaw, R = Roll";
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
            {
                constexpr const char* CamSpeedLabels[] = {
                    "T", "M", "Z"
                };

                float3 speed = cam->speedFactor();

                EditorComponentField camField = {};
                camField._name = "Speed";
                camField._range = { 0.001f, std::max(Camera::MAX_CAMERA_MOVE_SPEED, Camera::MAX_CAMERA_TURN_SPEED)};
                camField._labels = CamSpeedLabels;
                camField._basicType = PushConstantType::VEC3;
                camField._type = EditorComponentFieldType::SLIDER_TYPE;
                camField._readOnly = false;
                camField._tooltip = "Change camera speed factor. (units / second) \nT = Turn speed, M = Move speed, Z = Zoom speed";
                camField._data = speed._v;
                camField._resetValue = 5.f;
                camField._undoOwnerGUID = target._guid;
                camField._dataSetter = target.setter<float3>( []( Camera& live, const float3& value )
                {
                    live.speedFactor( value );
                } );
                sceneChanged = processField( camField ) || sceneChanged;
            }
            {
                float3 fwd = cam->viewMatrix().getForwardDirection();
                EditorComponentField camField = {};
                camField._name = "Forward";
                camField._basicType = PushConstantType::VEC3;
                camField._type = EditorComponentFieldType::PUSH_TYPE;
                camField._readOnly = true;
                camField._data = fwd._v;
                sceneChanged = processField( camField ) || sceneChanged;
            }
            {
                F32 aspect = cam->snapshot()._aspectRatio;
                EditorComponentField camField = {};
                camField._name = "Aspect";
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
                F32 horizontalFoV = cam->getHorizontalFoV();
                EditorComponentField camField = {};
                camField._name = "FoV (horizontal)";
                camField._basicType = PushConstantType::FLOAT;
                camField._type = EditorComponentFieldType::PUSH_TYPE;
                camField._readOnly = false;
                camField._data = &horizontalFoV;
                camField._undoOwnerGUID = target._guid;
                camField._dataSetter = target.setter<F32>( []( Camera& live, const F32 value )
                {
                    live.setHorizontalFoV( value );
                } );
                sceneChanged = processField( camField ) || sceneChanged;
            }
            {
                float2 zPlanes = cam->snapshot()._zPlanes;
                EditorComponentField camField = {};
                camField._name = "zPlanes";
                camField._basicType = PushConstantType::VEC2;
                camField._type = EditorComponentFieldType::PUSH_TYPE;
                camField._readOnly = false;
                camField._data = zPlanes._v;
                camField._undoOwnerGUID = target._guid;
                camField._dataSetter = target.setter<float2>( []( Camera& live, const float2& value )
                {
                    if ( live.snapshot()._isOrthoCamera )
                    {
                        live.setProjection( live.orthoRect(), value );
                    }
                    else
                    {
                        live.setProjection( live.snapshot()._aspectRatio, live.snapshot()._fov, value );
                    }
                } );
                sceneChanged = processField( camField ) || sceneChanged;
            }
            if ( cam->snapshot()._isOrthoCamera )
            {
                float4 orthoRect = cam->orthoRect();
                EditorComponentField camField = {};
                camField._name = "Ortho";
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
                worldMatrixField._name = "View Matrix";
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
                projMatrixField._name = "Projection Matrix";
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
                if ( ImGui::Checkbox( "Draw debug frustum", &drawFustrum ) )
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
                    ImGui::Checkbox( "Update realtime", &realtime );
                    const bool update = realtime || ImGui::Button( "Update frustum" );
                    if ( update )
                    {
                        frust = cam->getFrustum();
                    }
                    ImGui::PushID( cam->resourceName().c_str() );
                    ImGui::ColorEdit3( "Frust Colour", colour._v, ImGuiColorEditFlags_DefaultOptions_ );
                    ImGui::PopID();
                }
                ImGui::PopID();
            }
            {
                F32 radius = cam->maxRadius();
                EditorComponentField camField = {};
                camField._name = "MAX Radius";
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
                camField._name = "MIN Radius";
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
                camField._name = "Current Radius";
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
            if ( ImGui::CollapsingHeader( fieldName, ImGuiTreeNodeFlags_OpenOnArrow | ImGuiTreeNodeFlags_SpanAvailWidth | ((fieldWasOpen || fieldAlwaysOpen) ? ImGuiTreeNodeFlags_DefaultOpen : 0u) ) )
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
                ImGui::SameLine( xOffset );
                if ( ImGui::Button( ICON_FK_SEARCH" INSPECT", ImVec2( smallButtonWidth, 20 ) ) )
                {
                    Attorney::EditorGeneralWidget::inspectMemory( _context.editor(), std::make_pair( comp, sizeof( EditorComponent ) ) );
                }
                if ( !isLockedField && comp->componentType() != ComponentType::COUNT && !IsRequiredComponentType( sgnNode, comp->componentType() ) )
                {
                    ImGui::SameLine();
                    if ( ImGui::Button( ICON_FK_MINUS" REMOVE", ImVec2( smallButtonWidth, 20 ) ) )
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
                    ImGui::SetTooltip( "Always keep this component visible in the editor regardless of the currently selected scene node" );
                    skipAutoTooltip( true );
                }
                ImGui::Separator();
                vector<EditorComponentField>& fields = Attorney::EditorComponentEditor::fields( *comp );
                PointLightComponent* point = comp->componentType() == ComponentType::POINT_LIGHT ? sgnNode->get<PointLightComponent>() : nullptr;
                for ( EditorComponentField& field : fields )
                {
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
                    if ( processField( field ) && !field._readOnly )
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
                       ImGui::Text("Probe ID: %d", probe->getGUID());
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
                        if ( ImGui::CollapsingHeader( "Light Shadow Settings", ImGuiTreeNodeFlags_OpenOnArrow | ImGuiTreeNodeFlags_SpanAvailWidth ) )
                        {
                            ImGui::Text( "Shadow Offset: %d", to_U32( light->getShadowArrayOffset() ) );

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

                    if ( ImGui::CollapsingHeader( "Scene Shadow Settings", ImGuiTreeNodeFlags_OpenOnArrow | ImGuiTreeNodeFlags_SpanAvailWidth ) )
                    {
                        auto& projectManager = context().kernel().projectManager();
                        Scene* activeScene = projectManager->activeProject()->getActiveScene();
                        auto& activeSceneState = activeScene->state();

                        {
                            F32 bleedBias = activeSceneState->lightBleedBias();
                            EditorComponentField tempField = {};
                            tempField._name = "Light bleed bias";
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
                            tempField._name = "Minimum variance";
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

    void PropertyWindow::drawInternal()
    {
        PROFILE_SCOPE_AUTO( Divide::Profiler::Category::GUI );

        constexpr F32 buttonWidth = 105.0f;
        constexpr F32 smallButtonWidth = 90.0f;

        skipAutoTooltip( false );

        bool sceneChanged = false;
        F32 xOffset = ImGui::GetWindowSize().x * 0.5f - (smallButtonWidth * 2);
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
                        ImGui::SetTooltip( "When ticked, prevents selection of a different node" );
                        skipAutoTooltip( true );
                    }
                    if ( selectionLocked )
                    {
                        lockSolutionExplorer = true;
                    }
                    ImGui::Separator();

                    // Root
                    if ( sgnNode->parent() == nullptr )
                    {
                        ImGui::Separator();
                    }

                    EditorComponent* nodeComp = sgnNode->node()->editorComponent();
                    if ( nodeComp != nullptr && lockedGUID != nodeComp->getGUID() && printComponent( sgnNode, nodeComp, xOffset, smallButtonWidth))
                    {
                        sceneChanged = true;
                    }

                    vector<EditorComponent*>& editorComp = Attorney::SceneGraphNodeEditor::editorComponents( sgnNode );
                    for ( EditorComponent* comp : editorComp )
                    {
                        if ( lockedGUID != comp->getGUID() && printComponent( sgnNode, comp, xOffset, smallButtonWidth ) )
                        {
                            sceneChanged = true;
                        }
                    }
                    ImGui::Separator();
                    ImGui::NewLine();
                    ImGui::NewLine();
                    ImGui::SameLine( ImGui::GetWindowSize().x * 0.5f - (buttonWidth * 0.5f) );
                    if ( ImGui::Button( ICON_FK_FLOPPY_O" Save Node", ImVec2( buttonWidth, 25 ) ) )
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

            xOffset = ImGui::GetWindowSize().x - buttonWidth - 20.0f;
            ImGui::NewLine();
            ImGui::Separator();
            ImGui::NewLine();
            ImGui::SameLine( xOffset );
            if ( ImGui::Button( ICON_FK_PLUS" ADD NEW", ImVec2( buttonWidth, 25 ) ) )
            {
                Util::OpenCenteredPopup( "COMP_SELECTION_GROUP" );
            }
            static ComponentType selectedType = ComponentType::COUNT;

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

                    if ( ImGui::Selectable( TypeUtil::ComponentTypeToString( type ) ) )
                    {
                        selectedType = type;
                    }
                }
                ImGui::EndPopup();
            }
            if ( selectedType != ComponentType::COUNT )
            {
                Util::OpenCenteredPopup( "Add new component" );
            }

            if ( ImGui::BeginPopupModal( "Add new component", nullptr, ImGuiWindowFlags_AlwaysAutoResize ) )
            {
                ImGui::Text( "Add new %s component?", TypeUtil::ComponentTypeToString( selectedType ) );
                ImGui::Separator();

                if ( Util::ConfirmButton( "OK", ImVec2( 120, 0 ) ) )
                {
                    if ( Attorney::EditorGeneralWidget::addComponent( _context.editor(), crtSelections, selectedType ) )
                    {
                        sceneChanged = true;
                    }
                    selectedType = ComponentType::COUNT;
                    ImGui::CloseCurrentPopup();
                }

                ImGui::SetItemDefaultFocus();
                ImGui::SameLine();
                if ( Util::CancelButton( "Cancel", ImVec2( 120, 0 ) ) )
                {
                    selectedType = ComponentType::COUNT;
                    ImGui::CloseCurrentPopup();
                }
                ImGui::EndPopup();
            }
        }
        else
        {
            ImGui::Separator();
            ImGui::Text( "Please select a scene node \n to inspect its properties" );
            ImGui::Separator();
        }

        if ( _previewTexture != INVALID_HANDLE<Texture> )
        {
            if ( Attorney::EditorGeneralWidget::modalTextureView( _context.editor(), Util::StringFormat( "Image Preview: {}", Get(_previewTexture)->resourceName().c_str() ).c_str(), _previewTexture, float2( 512, 512 ), true, false ) )
            {
                _previewTexture = INVALID_HANDLE<Texture>;
            }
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
        return activeScene->sceneGraph()->findNode( guid );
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
                if (ImGui::InputText(field._name.c_str(), value.data(), 256, ImGuiInputTextFlags_EnterReturnsTrue))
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
                    ret = ImGui::BeginCombo( "", field.getDisplayName( crtMode ) );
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
                                    typeUndo._name = "Drop Down Selection";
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
                    bbField._name = "Min ";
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
                    bbField._name = "Max ";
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
                    bbField._name = "Half Extents ";
                    bbField._basicType = PushConstantType::VEC3;
                    bbField._type = EditorComponentFieldType::PUSH_TYPE;
                    bbField._readOnly = true;
                    bbField._data = halfExtent;
                    bbField._hexadecimal = field._hexadecimal;
                    ret = processField( bbField ) || ret;
                }
                {
                    EditorComponentField bbField = {};
                    bbField._name = "Center ";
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
                    bbField._name = "Center ";
                    bbField._basicType = PushConstantType::VEC3;
                    bbField._type = EditorComponentFieldType::PUSH_TYPE;
                    bbField._readOnly = true;
                    bbField._hexadecimal = field._hexadecimal;
                    bbField._data = position._v;
                    ret = processField( bbField ) || ret;
                }
                {
                    EditorComponentField bbField = {};
                    bbField._name = "Half Extents ";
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
                    Util::StringFormatTo( bbField._name, "Axis [ {} ]", i );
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
                    bbField._name = "Center ";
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
                    bbField._name = "Radius ";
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

            case EditorComponentFieldType::MATERIAL:
            {
                DIVIDE_ASSERT( !field._dataSetter, "Need direct access to memory" );
                ret = processMaterial( field.getPtr<Material>(), field._readOnly, field._hexadecimal, field._undoOwnerGUID );
            }break;
            default:
            case EditorComponentFieldType::COUNT: break;
        }

        if ( !skipAutoTooltip() && ImGui::IsItemHovered( ImGuiHoveredFlags_AllowWhenDisabled ) )
        {
            ImGui::SetTooltip( field._tooltip.empty() ? field._name.c_str() : field._tooltip.c_str() );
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
        const TransformValues defaultsBefore =
            Attorney::EditorPropertyWindow::SimulationDefaultTransform( _parent, node );
        const auto commitEdit = [this, &node]( const U32 parts ) -> TransformValues
        {
            Attorney::EditorPropertyWindow::OnNodeTransformEdited( _parent, node, parts );
            return Attorney::EditorPropertyWindow::SimulationDefaultTransform( _parent, node );
        };

        const TransformComponent::ScalingMode scalingMode = transform->scalingMode();
        const U32  run       = Attorney::EditorPropertyWindow::SimulationRun( _parent );
        const auto editStart = [playing, run, &transformValues, &defaultsBefore, scalingMode, undoOwnerGUID](
                                   const Util::DrawReturnValue& result ) -> const TransformEditStart*
        {
            // An edit can still be held when Play starts
            if ( playing )
            {
                g_transformEditStarts.clear();
                return nullptr;
            }

            return g_transformEditStarts.update( { transformValues, defaultsBefore, run, scalingMode },
                                                 undoOwnerGUID,
                                                 result.activatedItem,
                                                 result.wasDeactivatedAfterEdit ? result.deactivatedItem : 0u,
                                                 result.wasReset );
        };

        const Util::DrawReturnValue positionResult =
            Util::DrawVec<F32, 3, true>( ImGuiDataType_Float, "Position", pos._v, positionFlags );
        if ( positionResult.wasChanged )
        {
            ret = true;
            transform->setPosition( pos );
            commitEdit( to_base( TransformType::TRANSLATION ) );
        }
        if ( const TransformEditStart* start = editStart( positionResult ) )
        {
            const TransformUndoState<float3> before{ start->_defaults, start->_values._translation, start->_simulationRun };
            const TransformUndoState<float3> after{ Attorney::EditorPropertyWindow::SimulationDefaultTransform( _parent, node ), pos, run };
            RegisterTransformUndo<float3>( _parent,                                                   //editor
                                           "Transform position",                                      //name
                                           before,                                                    //oldVal
                                           after,                                                     //newVal
                                           undoOwnerGUID,                                             //ownerGUID
                                           [this, transform]( const TransformUndoState<float3>& val ) //dataSetter
                                           {
                                               const bool fromDefaults = !Attorney::EditorPropertyWindow::SimulationBaselineActive( _parent ) ||
                                                                         Attorney::EditorPropertyWindow::SimulationRun( _parent ) != val._simulationRun;
                                               transform->setPosition( fromDefaults ? val._defaults._translation : val._value );
                                               Attorney::EditorPropertyWindow::OnNodeTransformRestored( _parent, *transform->parentSGN(), to_base( TransformType::TRANSLATION ), val._defaults );
                                           } );
        }

        const Util::DrawReturnValue rotationResult =
            Util::DrawVec<F32, 3, true>( ImGuiDataType_Float, "Rotation", &rot.x.value, rotationFlags );
        if ( rotationResult.wasChanged )
        {
            ret = true;
            transform->setRotationEuler( rot );
            commitEdit( to_base( TransformType::ROTATION ) );
        }
        if ( const TransformEditStart* start = editStart( rotationResult ) )
        {
            const TransformUndoState<vec3<Angle::DEGREES_F>> before{ start->_defaults, Angle::to_DEGREES( start->_values._orientation.getEuler() ), start->_simulationRun };
            const TransformUndoState<vec3<Angle::DEGREES_F>> after{ Attorney::EditorPropertyWindow::SimulationDefaultTransform( _parent, node ), rot, run };
            RegisterTransformUndo<vec3<Angle::DEGREES_F>>( _parent,                                                                   //editor
                                                           "Transform rotation",                                                      //name
                                                           before,                                                                    //oldVal
                                                           after,                                                                     //newVal
                                                           undoOwnerGUID,                                                             //ownerGUID
                                                           [this, transform]( const TransformUndoState<vec3<Angle::DEGREES_F>>& val ) //dataSetter
                                                           {
                                                               const bool fromDefaults = !Attorney::EditorPropertyWindow::SimulationBaselineActive( _parent ) ||
                                                                                         Attorney::EditorPropertyWindow::SimulationRun( _parent ) != val._simulationRun;
                                                               transform->setRotationEuler( fromDefaults ? Angle::to_DEGREES( val._defaults._orientation.getEuler() ) : val._value );
                                                               Attorney::EditorPropertyWindow::OnNodeTransformRestored( _parent, *transform->parentSGN(), to_base( TransformType::ROTATION ), val._defaults );
                                                           } );
        }

        bool nonUniformScalingEnabled = scalingMode != TransformComponent::ScalingMode::UNIFORM;

        Util::DrawReturnValue scaleResult;
        if ( nonUniformScalingEnabled )
        {
            scaleResult = Util::DrawVec<F32, 3, true>( ImGuiDataType_Float, "Scale", scale._v, scaleFlags, 1.f );
        }
        else
        {
            scaleResult = Util::DrawVec<F32, 1, true>( ImGuiDataType_Float, "Scale", scale._v, scaleFlags, 1.f );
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
            const TransformUndoState<ScaleUndoState> before{ start->_defaults, ScaleUndoState{ start->_values._scale, start->_scalingMode }, start->_simulationRun };
            const TransformUndoState<ScaleUndoState> after{ Attorney::EditorPropertyWindow::SimulationDefaultTransform( _parent, node ), ScaleUndoState{ Attorney::TransformComponentPropertyWindow::PendingLocalValues( *transform )._scale, transform->scalingMode() }, run };
            RegisterTransformUndo<ScaleUndoState>( _parent,                                                           //editor
                                                   "Transform scale",                                                 //name
                                                   before,                                                            //oldVal
                                                   after,                                                             //newVal
                                                   undoOwnerGUID,                                                     //ownerGUID
                                                   [this, transform]( const TransformUndoState<ScaleUndoState>& val ) //dataSetter
                                                   {
                                                       const bool fromDefaults = !Attorney::EditorPropertyWindow::SimulationBaselineActive( _parent ) ||
                                                                                 Attorney::EditorPropertyWindow::SimulationRun( _parent ) != val._simulationRun;
                                                       // Non-uniform mode stores every axis as captured
                                                       transform->scalingMode( TransformComponent::ScalingMode::NON_UNIFORM );
                                                       transform->setScale( fromDefaults ? val._defaults._scale : val._value._scale );
                                                       transform->scalingMode( val._value._mode );
                                                       Attorney::EditorPropertyWindow::OnNodeTransformRestored( _parent, *transform->parentSGN(), to_base( TransformType::SCALE ), val._defaults );
                                                   } );
        }

        ImGui::BeginDisabled( scaleReadOnly );
        if ( ImGui::Checkbox( "Non-uniform scaling", &nonUniformScalingEnabled ) )
        {
            const TransformComponent::ScalingMode newMode = nonUniformScalingEnabled ? TransformComponent::ScalingMode::NON_UNIFORM : TransformComponent::ScalingMode::UNIFORM;
            // Keyboard activation reports a checkbox toggle on key-down while the item stays active, so RegisterUndo's
            // IsItemDeactivatedAfterEdit path would drop it; both mode checkboxes record their change directly.
            UndoEntry<U32> undo = {};
            undo._type = PushConstantType::UINT;
            undo._name = "Non-uniform scaling";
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
            ImGui::SetTooltip( "Toggle per-axis independent scale values.\nAllow shear/tear/squash/etc.\nBreaks the scene hierarchy in many ways but should be fine for leaf nodes" );
            skipAutoTooltip( true );
        }

        ImGui::EndDisabled();

        ImGui::BeginDisabled( rotationReadOnly );
        const TransformComponent::RotationMode rotationMode = transform->rotationMode();
        bool parentRelativeRotations = rotationMode == TransformComponent::RotationMode::RELATIVE_TO_PARENT;
        if (ImGui::Checkbox("Parent-relative rotations", &parentRelativeRotations))
        {
            const TransformComponent::RotationMode newMode = parentRelativeRotations ? TransformComponent::RotationMode::RELATIVE_TO_PARENT : TransformComponent::RotationMode::LOCAL;
            UndoEntry<U32> undo = {};
            undo._type = PushConstantType::UINT;
            undo._name = "Parent-relative rotations";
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
            ImGui::SetTooltip("If enabled, the child objects will rotate AROUND the parent object's center as opposed to their own local center.\nExample: Solar sytem: In parent-relative mode, rotating the sun parent object will rotate the child planet objects around it.");
            skipAutoTooltip(true);
        }

        ImGui::EndDisabled();

        ImGui::BeginDisabled( transformReadOnly || rotationReadOnly || scaleReadOnly );
        if ( ImGui::Button( ICON_FK_UNDO" RESET", ImVec2( 90.f, 20 ) ) )
        {
            transform->reset();
            const TransformValues defaultsAfter = commitEdit( to_base( TransformType::ALL ) );
            const TransformUndoState<TransformValues> before{ defaultsBefore, transformValues, run };
            const TransformUndoState<TransformValues> after{ defaultsAfter, Attorney::TransformComponentPropertyWindow::PendingLocalValues( *transform ), run };
            RegisterTransformUndo<TransformValues>( _parent,                                                            //editor
                                                    "Transform Reset",                                                  //name
                                                    before,                                                             //oldVal
                                                    after,                                                              //newVal
                                                    undoOwnerGUID,                                                      //ownerGUID
                                                    [this, transform]( const TransformUndoState<TransformValues>& val ) //dataSetter
                                                    {
                                                        const bool fromDefaults = !Attorney::EditorPropertyWindow::SimulationBaselineActive( _parent ) ||
                                                                                  Attorney::EditorPropertyWindow::SimulationRun( _parent ) != val._simulationRun;
                                                        transform->setTransform( fromDefaults ? val._defaults : val._value );
                                                        Attorney::EditorPropertyWindow::OnNodeTransformRestored( _parent, *transform->parentSGN(), to_base( TransformType::ALL ), val._defaults );
                                                    } );
            ret = true;
        }
        ImGui::EndDisabled();
        Util::PopNarrowLabelWidth();
        return ret;
    }

    bool PropertyWindow::processMaterial( Material* material, bool readOnly, bool hex, const I64 undoOwnerGUID )
    {
        if ( material == nullptr )
        {
            return false;
        }

        if ( readOnly )
        {
            ImGui::BeginDisabled();
        }

        bool ret = false;
        const auto applyAllButton = [&ret]( I32& idInOut, const bool disabled, const Material& source, auto&& predicate )
        {
            const bool applied = ApplyAllButton( idInOut, disabled, source, FWD( predicate ) );
            ret = applied || ret;
            return applied;
        };
        static RenderStagePass currentStagePass{ RenderStage::DISPLAY, RenderPassType::MAIN_PASS };
        {
            const char* crtStageName = TypeUtil::RenderStageToString( currentStagePass._stage );
            const char* crtPassName = TypeUtil::RenderPassTypeToString( currentStagePass._passType );
            if ( ImGui::BeginCombo( "Stage", crtStageName, ImGuiComboFlags_PopupAlignLeft ) )
            {
                for ( U8 n = 0; n < to_U8( RenderStage::COUNT ); ++n )
                {
                    const RenderStage mode = static_cast<RenderStage>(n);
                    const bool isSelected = currentStagePass._stage == mode;

                    if ( ImGui::Selectable( TypeUtil::RenderStageToString( mode ), isSelected ) )
                    {
                        currentStagePass._stage = mode;
                    }
                    if ( isSelected )
                    {
                        ImGui::SetItemDefaultFocus();
                    }
                }
                ImGui::EndCombo();
            }
            if ( ImGui::BeginCombo( "PassType", crtPassName, ImGuiComboFlags_PopupAlignLeft ) )
            {
                for ( U8 n = 0; n < to_U8( RenderPassType::COUNT ); ++n )
                {
                    const RenderPassType pass = static_cast<RenderPassType>(n);
                    const bool isSelected = currentStagePass._passType == pass;

                    if ( ImGui::Selectable( TypeUtil::RenderPassTypeToString( pass ), isSelected ) )
                    {
                        currentStagePass._passType = pass;
                    }
                    if ( isSelected )
                    {
                        ImGui::SetItemDefaultFocus();
                    }
                }
                ImGui::EndCombo();
            }

            {
                constexpr U8 min = 0u, max = to_U8( RenderStagePass::VariantType::COUNT ) - 1u;
                ImGui::SliderScalar( "Variant", ImGuiDataType_U8, &currentStagePass._variant, &min, &max, nullptr, ImGuiSliderFlags_AlwaysClamp );
            }
            {
                constexpr U8 min = 0u, max = to_U8( RenderStagePass::PassIndex::COUNT );
                ImGui::SliderScalar( "Pass", ImGuiDataType_U16, &currentStagePass._pass, &min, &max );
            }

            ImGui::InputScalar( "Index", ImGuiDataType_U16, &currentStagePass._index, nullptr, nullptr, (hex ? "%08X" : nullptr), (hex ? ImGuiInputTextFlags_CharsHexadecimal : 0u) );
        }

        RenderStateBlock stateBlock{};
        string shaderName = "None";
        ShaderProgram* program = nullptr;
        if ( currentStagePass._stage != RenderStage::COUNT && currentStagePass._passType != RenderPassType::COUNT )
        {
            const Handle<ShaderProgram> shaderHandle = material->computeAndGetProgramHandle( currentStagePass );
            if ( shaderHandle != INVALID_HANDLE<ShaderProgram> )
            {
                program = Get( shaderHandle );
                shaderName = program->resourceName().c_str();
            }
            else
            {
                shaderName = material->shaderPending( currentStagePass ) ? "Loading..." : "Failed";
            }
            stateBlock = material->getOrCreateRenderStateBlock( currentStagePass );
        }

        ImGui::Text("Skinning Mode: %s", TypeUtil::SkinningModeToString(material->properties().skinningMode()));

        if ( ImGui::CollapsingHeader( ("Program: " + shaderName).c_str() ) )
        {
            if ( program != nullptr )
            {
                const ShaderProgramDescriptor& descriptor = program->descriptor();
                for ( const ShaderModuleDescriptor& module : descriptor._modules )
                {
                    const char* stages[] = { "PS", "VS", "GS", "HS", "DS","CS" };
                    if ( ImGui::CollapsingHeader( Util::StringFormat( "{}: File [ {} ] Variant [ {} ]",
                                                                      stages[to_base( module._moduleType )],
                                                                      module._sourceFile.data(),
                                                                      module._variant.empty() ? "-" : module._variant.c_str() ).c_str() ) )
                    {
                        ImGui::Text( "Defines: " );
                        ImGui::Separator();
                        for ( const auto& [text, appendPrefix] : module._defines )
                        {
                            ImGui::Text( text.c_str() );
                        }
                        if ( ImGui::Button( "Open Source File" ) )
                        {
                            const ResourcePath& textEditor = Attorney::EditorGeneralWidget::externalTextEditorPath( _context.editor() );
                            if ( textEditor.empty() )
                            {
                                Attorney::EditorGeneralWidget::showStatusMessage( _context.editor(), "ERROR: No text editor specified!", Time::SecondsToMilliseconds<F32>( 3 ), true );
                            }
                            else
                            {
                                if ( openFile( textEditor.string(), Paths::Shaders::GLSL::g_GLSLShaderLoc, module._sourceFile.c_str() ) != FileError::NONE )
                                {
                                    Attorney::EditorGeneralWidget::showStatusMessage( _context.editor(), "ERROR: Couldn't open specified source file!", Time::SecondsToMilliseconds<F32>( 3 ), true );
                                }
                            }
                        }
                    }
                    if ( !descriptor._globalDefines.empty() )
                    {
                        ImGui::Text( "Global Defines: " );
                        ImGui::Separator();
                        for ( const auto& [text, appendPrefix] : descriptor._globalDefines )
                        {
                            ImGui::Text( text.c_str() );
                        }
                    }
                }

                ImGui::Separator();
                if ( ImGui::Button( "Rebuild from source" ) && !readOnly )
                {
                    Attorney::EditorGeneralWidget::showStatusMessage( _context.editor(), "Rebuilding shader from source ...", Time::SecondsToMilliseconds<F32>( 3 ), false );
                    bool skipped = false;
                    if ( !program->recompile( skipped ) )
                    {
                        Attorney::EditorGeneralWidget::showStatusMessage( _context.editor(), "ERROR: Failed to rebuild shader from source!", Time::SecondsToMilliseconds<F32>( 3 ), true );
                    }
                    else
                    {
                        Attorney::EditorGeneralWidget::showStatusMessage( _context.editor(), skipped ? "Rebuilt shader not needed!" : "Rebuilt shader from source!", Time::SecondsToMilliseconds<F32>( 3 ), false );
                        ret = true;
                    }
                }
                ImGui::Separator();
            }
        }

        const size_t stateHash = GetHash(stateBlock);
        static bool renderStateWasOpen = false;
        if ( !ImGui::CollapsingHeader( Util::StringFormat( "Render State: {}", stateHash ).c_str(), (renderStateWasOpen ? ImGuiTreeNodeFlags_DefaultOpen : 0u) | ImGuiTreeNodeFlags_SpanAvailWidth ) )
        {
            renderStateWasOpen = false;
        }
        else if ( stateHash > 0 )
        {
            renderStateWasOpen = true;

            bool changed = false;
            {
                P32 colourWrite = stateBlock._colourWrite;
                constexpr const char* const names[] = { "R", "G", "B", "A" };

                for ( U8 i = 0; i < 4; ++i )
                {
                    if ( i > 0 )
                    {
                        ImGui::SameLine();
                    }

                    bool val = colourWrite.b[i] == 1;
                    if ( ImGui::Checkbox( names[i], &val ) )
                    {
                        const auto channel = [i]( RenderStateBlock& block ) -> U8&
                        {
                            return block._colourWrite.b[i];
                        };
                        RegisterUndo<bool, false>( _parent, PushConstantType::BOOL, !val, val, "Colour Mask",
                                                   RenderStateUndoSetter( material, currentStagePass, channel ), undoOwnerGUID );
                        colourWrite.b[i] = val ? 1 : 0;
                        stateBlock._colourWrite = colourWrite;
                        changed = true;
                    }
                }
            }

            F32 zBias = stateBlock._zBias;
            F32 zUnits = stateBlock._zUnits;
            {
                EditorComponentField tempField = {};
                tempField._name = "ZBias";
                tempField._basicType = PushConstantType::FLOAT;
                tempField._type = EditorComponentFieldType::PUSH_TYPE;
                tempField._readOnly = readOnly;
                tempField._data = &zBias;
                tempField._range = { 0.0f, 1000.0f };
                tempField._undoOwnerGUID = undoOwnerGUID;
                const RenderStagePass tempPass = currentStagePass;
                F32* zBiasPtr = &zBias;
                tempField._dataSetter = [material, tempPass, zBiasPtr]( const void* data, [[maybe_unused]] void* user_data)
                {
                    const F32 value = *static_cast<const F32*>(data);
                    *zBiasPtr = value;
                    RenderStateBlock block = material->getOrCreateRenderStateBlock( tempPass );
                    block._zBias = value;
                    material->setRenderStateBlock( block, tempPass._stage, tempPass._passType, tempPass._variant );
                };
                // Undo must not retain zBiasPtr (stack local). Capture material + pass only.
                tempField._undoDataSetterFactory = [material, tempPass]( [[maybe_unused]] const void* oldValue, [[maybe_unused]] const void* newValue )
                {
                    return [material, tempPass]( const void* data )
                    {
                        const F32 value = *static_cast<const F32*>(data);
                        RenderStateBlock block = material->getOrCreateRenderStateBlock( tempPass );
                        block._zBias = value;
                        material->setRenderStateBlock( block, tempPass._stage, tempPass._passType, tempPass._variant );
                    };
                };
                changed = processField( tempField ) || changed;
                stateBlock._zBias = zBias;
            }
            {
                EditorComponentField tempField = {};
                tempField._name = "ZUnits";
                tempField._basicType = PushConstantType::FLOAT;
                tempField._type = EditorComponentFieldType::PUSH_TYPE;
                tempField._readOnly = readOnly;
                tempField._data = &zUnits;
                tempField._range = { 0.0f, 65536.0f };
                tempField._undoOwnerGUID = undoOwnerGUID;
                const RenderStagePass tempPass = currentStagePass;
                F32* zUnitsPtr = &zUnits;
                tempField._dataSetter = [material, tempPass, zUnitsPtr]( const void* data, [[maybe_unused]] void* user_data)
                {
                    const F32 value = *static_cast<const F32*>(data);
                    *zUnitsPtr = value;
                    RenderStateBlock block = material->getOrCreateRenderStateBlock( tempPass );
                    block._zUnits = value;
                    material->setRenderStateBlock( block, tempPass._stage, tempPass._passType, tempPass._variant );
                };
                tempField._undoDataSetterFactory = [material, tempPass]( [[maybe_unused]] const void* oldValue, [[maybe_unused]] const void* newValue )
                {
                    return [material, tempPass]( const void* data )
                    {
                        const F32 value = *static_cast<const F32*>(data);
                        RenderStateBlock block = material->getOrCreateRenderStateBlock( tempPass );
                        block._zUnits = value;
                        material->setRenderStateBlock( block, tempPass._stage, tempPass._passType, tempPass._variant );
                    };
                };
                changed = processField( tempField ) || changed;
                stateBlock._zUnits = zUnits;
            }

            ImGui::Text( "Tessellation control points: %d", stateBlock._tessControlPoints );
            {
                CullMode cMode = stateBlock._cullMode;

                static UndoEntry<I32> cullUndo = {};
                const char* crtMode = TypeUtil::CullModeToString( cMode );
                if ( ImGui::BeginCombo( "Cull Mode", crtMode, ImGuiComboFlags_PopupAlignLeft ) )
                {
                    for ( U8 n = 0; n < to_U8( CullMode::COUNT ); ++n )
                    {
                        const CullMode mode = static_cast<CullMode>(n);
                        const bool isSelected = cMode == mode;

                        if ( ImGui::Selectable( TypeUtil::CullModeToString( mode ), isSelected ) )
                        {
                            cullUndo._type = PushConstantType::INT;
                            cullUndo._name = "Cull Mode";
                            cullUndo._oldVal = to_I32( cMode );
                            cullUndo._newVal = to_I32( mode );
                            cullUndo._ownerGUID = undoOwnerGUID;
                            cullUndo._dataSetter = RenderStateUndoSetter( material, currentStagePass, &RenderStateBlock::_cullMode );
                            _context.editor().registerUndoEntry( cullUndo );

                            cMode = mode;
                            stateBlock._cullMode = mode;
                            changed = true;
                        }
                        if ( isSelected )
                        {
                            ImGui::SetItemDefaultFocus();
                        }
                    }
                    ImGui::EndCombo();
                }
            }
            {
                static UndoEntry<I32> fillUndo = {};
                FillMode fMode = stateBlock._fillMode;
                const char* crtMode = TypeUtil::FillModeToString( fMode );
                if ( ImGui::BeginCombo( "Fill Mode", crtMode, ImGuiComboFlags_PopupAlignLeft ) )
                {
                    for ( U8 n = 0; n < to_U8( FillMode::COUNT ); ++n )
                    {
                        const FillMode mode = static_cast<FillMode>(n);
                        const bool isSelected = fMode == mode;

                        if ( ImGui::Selectable( TypeUtil::FillModeToString( mode ), isSelected ) )
                        {
                            fillUndo._type = PushConstantType::INT;
                            fillUndo._name = "Fill Mode";
                            fillUndo._oldVal = to_I32( fMode );
                            fillUndo._newVal = to_I32( mode );
                            fillUndo._ownerGUID = undoOwnerGUID;
                            fillUndo._dataSetter = RenderStateUndoSetter( material, currentStagePass, &RenderStateBlock::_fillMode );
                            _context.editor().registerUndoEntry( fillUndo );

                            fMode = mode;
                            stateBlock._fillMode = mode;
                            changed = true;
                        }
                        if ( isSelected )
                        {
                            ImGui::SetItemDefaultFocus();
                        }
                    }
                    ImGui::EndCombo();
                }
            }

            U32 stencilReadMask = stateBlock._stencilMask;
            U32 stencilWriteMask = stateBlock._stencilWriteMask;
            if ( ImGui::InputScalar( "Stencil mask", ImGuiDataType_U32, &stencilReadMask, nullptr, nullptr, "%08X", ImGuiInputTextFlags_CharsHexadecimal ) )
            {
                RegisterUndo<U32, false>( _parent, PushConstantType::UINT, stateBlock._stencilMask, stencilReadMask, "Stencil mask",
                                          RenderStateUndoSetter( material, currentStagePass, &RenderStateBlock::_stencilMask ), undoOwnerGUID );

                stateBlock._stencilMask = stencilReadMask;
                changed = true;
            }

            if ( ImGui::InputScalar( "Stencil write mask", ImGuiDataType_U32, &stencilWriteMask, nullptr, nullptr, "%08X", ImGuiInputTextFlags_CharsHexadecimal ) )
            {
                RegisterUndo<U32, false>( _parent, PushConstantType::UINT, stateBlock._stencilWriteMask, stencilWriteMask, "Stencil write mask",
                                          RenderStateUndoSetter( material, currentStagePass, &RenderStateBlock::_stencilWriteMask ), undoOwnerGUID );

                stateBlock._stencilWriteMask = stencilWriteMask;
                changed = true;
            }
            {
                static UndoEntry<I32> depthUndo = {};
                const char* crtMode = TypeUtil::ComparisonFunctionToString( stateBlock._zFunc );
                if ( ImGui::BeginCombo( "Depth function", crtMode, ImGuiComboFlags_PopupAlignLeft ) )
                {
                    for ( U8 n = 0; n < to_U8( ComparisonFunction::COUNT ); ++n )
                    {
                        const ComparisonFunction func = static_cast<ComparisonFunction>(n);
                        const bool isSelected = stateBlock._zFunc == func;

                        if ( ImGui::Selectable( TypeUtil::ComparisonFunctionToString( func ), isSelected ) )
                        {
                            depthUndo._type = PushConstantType::INT;
                            depthUndo._name = "Depth function";
                            depthUndo._oldVal = to_I32( stateBlock._zFunc );
                            depthUndo._newVal = to_I32( func );
                            depthUndo._ownerGUID = undoOwnerGUID;
                            depthUndo._dataSetter = RenderStateUndoSetter( material, currentStagePass, &RenderStateBlock::_zFunc );
                            _context.editor().registerUndoEntry( depthUndo );

                            stateBlock._zFunc = func;
                            changed = true;
                        }
                        if ( isSelected )
                        {
                            ImGui::SetItemDefaultFocus();
                        }
                    }
                    ImGui::EndCombo();
                }
            }

            bool stencilDirty = false;
            U32 stencilRef = stateBlock._stencilRef;
            bool stencilEnabled = stateBlock._stencilEnabled;
            StencilOperation sFailOp = stateBlock._stencilFailOp;
            StencilOperation sZFailOp = stateBlock._stencilZFailOp;
            StencilOperation sPassOp = stateBlock._stencilPassOp;
            ComparisonFunction sFunc = stateBlock._stencilFunc;

            if ( ImGui::InputScalar( "Stencil reference mask", ImGuiDataType_U32, &stencilRef, nullptr, nullptr, "%08X", ImGuiInputTextFlags_CharsHexadecimal ) )
            {
                RegisterUndo<U32, false>( _parent, PushConstantType::UINT, stateBlock._stencilRef, stencilRef, "Stencil reference mask",
                                          RenderStateUndoSetter( material, currentStagePass, &RenderStateBlock::_stencilRef ), undoOwnerGUID );
                stencilDirty = true;
            }

            {
                static UndoEntry<I32> stencilUndo = {};
                const char* crtMode = TypeUtil::StencilOperationToString( sFailOp );
                if ( ImGui::BeginCombo( "Stencil fail op", crtMode, ImGuiComboFlags_PopupAlignLeft ) )
                {
                    for ( U8 n = 0; n < to_U8( StencilOperation::COUNT ); ++n )
                    {
                        const StencilOperation op = static_cast<StencilOperation>(n);
                        const bool isSelected = sFailOp == op;

                        if ( ImGui::Selectable( TypeUtil::StencilOperationToString( op ), isSelected ) )
                        {
                            stencilUndo._type = PushConstantType::INT;
                            stencilUndo._name = "Stencil fail op";
                            stencilUndo._oldVal = to_I32( sFailOp );
                            stencilUndo._newVal = to_I32( op );
                            stencilUndo._ownerGUID = undoOwnerGUID;
                            stencilUndo._dataSetter = RenderStateUndoSetter( material, currentStagePass, &RenderStateBlock::_stencilFailOp );
                            _context.editor().registerUndoEntry( stencilUndo );

                            sFailOp = op;
                            stencilDirty = true;
                        }
                        if ( isSelected )
                        {
                            ImGui::SetItemDefaultFocus();
                        }
                    }
                    ImGui::EndCombo();
                }
            }
            {
                static UndoEntry<I32> stencilUndo = {};
                const char* crtMode = TypeUtil::StencilOperationToString( sZFailOp );
                if ( ImGui::BeginCombo( "Stencil depth fail op", crtMode, ImGuiComboFlags_PopupAlignLeft ) )
                {
                    for ( U8 n = 0; n < to_U8( StencilOperation::COUNT ); ++n )
                    {
                        const StencilOperation op = static_cast<StencilOperation>(n);
                        const bool isSelected = sZFailOp == op;

                        if ( ImGui::Selectable( TypeUtil::StencilOperationToString( op ), isSelected ) )
                        {
                            stencilUndo._type = PushConstantType::INT;
                            stencilUndo._name = "Stencil depth fail op";
                            stencilUndo._oldVal = to_I32( sZFailOp );
                            stencilUndo._newVal = to_I32( op );
                            stencilUndo._ownerGUID = undoOwnerGUID;
                            stencilUndo._dataSetter = RenderStateUndoSetter( material, currentStagePass, &RenderStateBlock::_stencilZFailOp );
                            _context.editor().registerUndoEntry( stencilUndo );

                            sZFailOp = op;
                            stencilDirty = true;
                        }
                        if ( isSelected )
                        {
                            ImGui::SetItemDefaultFocus();
                        }
                    }
                    ImGui::EndCombo();
                }
            }
            {
                static UndoEntry<I32> stencilUndo = {};
                const char* crtMode = TypeUtil::StencilOperationToString( sPassOp );
                if ( ImGui::BeginCombo( "Stencil pass op", crtMode, ImGuiComboFlags_PopupAlignLeft ) )
                {
                    for ( U8 n = 0; n < to_U8( StencilOperation::COUNT ); ++n )
                    {
                        const StencilOperation op = static_cast<StencilOperation>(n);
                        const bool isSelected = sPassOp == op;

                        if ( ImGui::Selectable( TypeUtil::StencilOperationToString( op ), isSelected ) )
                        {

                            stencilUndo._type = PushConstantType::INT;
                            stencilUndo._name = "Stencil pass op";
                            stencilUndo._oldVal = to_I32( sPassOp );
                            stencilUndo._newVal = to_I32( op );
                            stencilUndo._ownerGUID = undoOwnerGUID;
                            stencilUndo._dataSetter = RenderStateUndoSetter( material, currentStagePass, &RenderStateBlock::_stencilPassOp );
                            _context.editor().registerUndoEntry( stencilUndo );

                            sPassOp = op;
                            stencilDirty = true;
                        }
                        if ( isSelected )
                        {
                            ImGui::SetItemDefaultFocus();
                        }
                    }
                    ImGui::EndCombo();
                }
            }
            {
                static UndoEntry<I32> stencilUndo = {};
                const char* crtMode = TypeUtil::ComparisonFunctionToString( sFunc );
                if ( ImGui::BeginCombo( "Stencil function", crtMode, ImGuiComboFlags_PopupAlignLeft ) )
                {
                    for ( U8 n = 0; n < to_U8( ComparisonFunction::COUNT ); ++n )
                    {
                        const ComparisonFunction mode = static_cast<ComparisonFunction>(n);
                        const bool isSelected = sFunc == mode;

                        if ( ImGui::Selectable( TypeUtil::ComparisonFunctionToString( mode ), isSelected ) )
                        {

                            stencilUndo._type = PushConstantType::INT;
                            stencilUndo._name = "Stencil function";
                            stencilUndo._oldVal = to_I32( sFunc );
                            stencilUndo._newVal = to_I32( mode );
                            stencilUndo._ownerGUID = undoOwnerGUID;
                            stencilUndo._dataSetter = RenderStateUndoSetter( material, currentStagePass, &RenderStateBlock::_stencilFunc );
                            _context.editor().registerUndoEntry( stencilUndo );

                            sFunc = mode;
                            stencilDirty = true;
                        }
                        if ( isSelected )
                        {
                            ImGui::SetItemDefaultFocus();
                        }
                    }
                    ImGui::EndCombo();
                }
            }

            bool frontFaceCCW = stateBlock._frontFaceCCW;
            if ( ImGui::Checkbox( "CCW front face", &frontFaceCCW ) )
            {
                RegisterUndo<bool, false>( _parent, PushConstantType::BOOL, !frontFaceCCW, frontFaceCCW, "CCW front face",
                                           RenderStateUndoSetter( material, currentStagePass, &RenderStateBlock::_frontFaceCCW ), undoOwnerGUID );

                stateBlock._frontFaceCCW = frontFaceCCW;
                changed = true;
            }

            bool scissorEnabled = stateBlock._scissorTestEnabled;
            if ( ImGui::Checkbox( "Scissor test", &scissorEnabled ) )
            {
                RegisterUndo<bool, false>( _parent, PushConstantType::BOOL, !scissorEnabled, scissorEnabled, "Scissor test",
                                           RenderStateUndoSetter( material, currentStagePass, &RenderStateBlock::_scissorTestEnabled ), undoOwnerGUID );

                stateBlock._scissorTestEnabled = scissorEnabled;
                changed = true;
            }

            bool depthTestEnabled = stateBlock._depthTestEnabled;
            if ( ImGui::Checkbox( "Depth test", &depthTestEnabled ) )
            {
                RegisterUndo<bool, false>( _parent, PushConstantType::BOOL, !depthTestEnabled, depthTestEnabled, "Depth test",
                                           RenderStateUndoSetter( material, currentStagePass, &RenderStateBlock::_depthTestEnabled ), undoOwnerGUID );

                stateBlock._depthTestEnabled = depthTestEnabled;
                changed = true;
            } 
            
            bool depthWriteEnabled = stateBlock._depthWriteEnabled;
            if ( ImGui::Checkbox( "Depth write", &depthWriteEnabled ) )
            {
                RegisterUndo<bool, false>( _parent, PushConstantType::BOOL, !depthWriteEnabled, depthWriteEnabled, "Depth write",
                                           RenderStateUndoSetter( material, currentStagePass, &RenderStateBlock::_depthWriteEnabled ), undoOwnerGUID );

                stateBlock._depthWriteEnabled = depthWriteEnabled;
                changed = true;
            }

            if ( ImGui::Checkbox( "Stencil test", &stencilEnabled ) )
            {
                RegisterUndo<bool, false>( _parent, PushConstantType::BOOL, !stencilEnabled, stencilEnabled, "Stencil test",
                                           RenderStateUndoSetter( material, currentStagePass, &RenderStateBlock::_stencilEnabled ), undoOwnerGUID );

                stencilDirty = true;
            }

            if ( stencilDirty )
            {
                stateBlock._stencilRef = stencilRef;
                stateBlock._stencilEnabled = stencilEnabled;
                stateBlock._stencilFailOp = sFailOp;
                stateBlock._stencilZFailOp = sZFailOp;
                stateBlock._stencilPassOp = sPassOp;
                stateBlock._stencilFunc = sFunc;
                changed = true;
            }

            if ( changed && !readOnly )
            {
                material->setRenderStateBlock( stateBlock, currentStagePass._stage, currentStagePass._passType, currentStagePass._variant );
                ret = true;
            }
        }

        static bool shadingModeWasOpen = false;
        const ShadingMode crtMode = material->properties().shadingMode();
        const char* crtModeName = TypeUtil::ShadingModeToString( crtMode );
        if ( !ImGui::CollapsingHeader( crtModeName, (shadingModeWasOpen ? ImGuiTreeNodeFlags_DefaultOpen : 0u) | ImGuiTreeNodeFlags_SpanAvailWidth ) )
        {
            shadingModeWasOpen = false;
        }
        else
        {
            skipAutoTooltip( true );

            shadingModeWasOpen = true;
            {
                static UndoEntry<I32> modeUndo = {};
                ImGui::PushItemWidth( 250 );
                if ( ImGui::BeginCombo( "[Shading Mode]", crtModeName, ImGuiComboFlags_PopupAlignLeft ) )
                {
                    for ( U8 n = 0; n < to_U8( ShadingMode::COUNT ); ++n )
                    {
                        const ShadingMode mode = static_cast<ShadingMode>(n);
                        const bool isSelected = crtMode == mode;

                        if ( ImGui::Selectable( TypeUtil::ShadingModeToString( mode ), isSelected ) )
                        {

                            modeUndo._type = PushConstantType::INT;
                            modeUndo._name = "Shading Mode";
                            modeUndo._oldVal = to_I32( crtMode );
                            modeUndo._newVal = to_I32( mode );
                            modeUndo._ownerGUID = undoOwnerGUID;
                            modeUndo._dataSetter = [material, mode]( [[maybe_unused]] const I32& data )
                            {
                                material->properties().shadingMode( mode );
                            };
                            _context.editor().registerUndoEntry( modeUndo );

                            material->properties().shadingMode( mode );
                        }
                        if ( isSelected )
                        {
                            ImGui::SetItemDefaultFocus();
                        }
                    }
                    ImGui::EndCombo();
                }
                ImGui::PopItemWidth();
            }
            I32 id = 0;

            applyAllButton( id, false, *material, []( const Material& baseMaterial, Material* matInstance )
                            {
                                matInstance->properties().shadingMode( baseMaterial.properties().shadingMode() );
                            } );

            bool fromTexture = false;
            Handle<Texture> texture = INVALID_HANDLE<Texture>;
            { //Base colour
                ImGui::Separator();
                ImGui::PushItemWidth( 250 );
                FColour4 diffuse = material->getBaseColour( fromTexture, texture );
                EditorComponentField albedoField = {};
                albedoField._name = "[Albedo]";
                albedoField._basicType = PushConstantType::FCOLOUR4;
                albedoField._type = EditorComponentFieldType::PUSH_TYPE;
                albedoField._readOnly = readOnly;
                albedoField._data = &diffuse;
                albedoField._undoOwnerGUID = undoOwnerGUID;
                albedoField._dataGetter = [material]( void* dataOut, [[maybe_unused]] void* user_data )
                {
                    *static_cast<FColour4*>(dataOut) = material->properties().baseColour();
                };
                albedoField._dataSetter = [material]( const void* col, [[maybe_unused]] void* user_data )
                {
                    material->properties().baseColour( *static_cast<const FColour4*>(col) );
                };
                if ( Util::colourInput4( _parent, albedoField ) )
                {
                    ret = true;
                }
                                         ImGui::PopItemWidth();
                                         if ( fromTexture && ImGui::IsItemHovered( ImGuiHoveredFlags_AllowWhenDisabled ) )
                                         {
                                             ImGui::SetTooltip( "Combined with the albedo texture by its texture operation" );
                                             skipAutoTooltip( true );
                                         }
                                         applyAllButton( id, readOnly, *material, []( const Material& baseMaterial, Material* matInstance )
                                                         {
                                                             matInstance->properties().baseColour( baseMaterial.properties().baseColour() );
                                                         } );
                                         if ( PreviewTextureButton( id, texture, !fromTexture ) )
                                         {
                                             _previewTexture = texture;
                                         }
                                         ImGui::Separator();
            }
            { //Second texture
                Handle<Texture> detailTex = material->getTexture( TextureSlot::UNIT1 );
                const bool ro = detailTex == INVALID_HANDLE<Texture>;
                ImGui::PushID( 4321234 + id++ );
                if ( ro || readOnly )
                {
                    ImGui::BeginDisabled();
                }

                bool showTexture = false;
                if ( ImGui::Button( "Detail Texture" ) )
                {
                    ret = true;
                    showTexture = true;
                }
                if ( ro || readOnly )
                {
                    ImGui::EndDisabled();
                }
                if ( ImGui::IsItemHovered( ImGuiHoveredFlags_AllowWhenDisabled ) )
                {
                    if ( ro )
                    {
                        ImGui::SetTooltip( "No detail texture specified!" );
                    }
                    else
                    {
                        ImGui::SetTooltip( Util::StringFormat( "Preview texture : {}", Get(detailTex)->assetName() ).c_str() );
                    }
                    skipAutoTooltip( true );
                }
                ImGui::PopID();
                if ( showTexture && !ro )
                {
                    _previewTexture = detailTex;
                }
            }
            { //Normal
                Handle<Texture> normalTex = material->getTexture( TextureSlot::NORMALMAP );
                const bool ro = normalTex == INVALID_HANDLE<Texture>;
                ImGui::PushID( 4321234 + id++ );
                if ( ro || readOnly )
                {
                    ImGui::BeginDisabled();
                }
                bool showTexture = false;
                if ( ImGui::Button( "Normal Map" ) )
                {
                    ret = true;
                    showTexture = true;
                }
                if ( ro || readOnly )
                {
                    ImGui::EndDisabled();
                }
                if ( ImGui::IsItemHovered( ImGuiHoveredFlags_AllowWhenDisabled ) )
                {
                    if ( ro )
                    {
                        ImGui::SetTooltip( "No normal map specified!" );
                    }
                    else
                    {
                        ImGui::SetTooltip( Util::StringFormat( "Preview texture : {}", Get(normalTex)->assetName() ).c_str() );
                    }
                    skipAutoTooltip( true );
                }
                ImGui::PopID();
                if ( showTexture && !ro )
                {
                    _previewTexture = normalTex;
                }
            }
            { //Emissive
                ImGui::Separator();

                ImGui::PushItemWidth( 250 );
                FColour3 emissive = material->getEmissive( fromTexture, texture );
                const bool multipliesTexture = fromTexture && material->getTextureInfo( TextureSlot::EMISSIVE )._operation != TextureOperation::NONE;
                // The emissive colour may exceed one. The picker and the integer display would clamp it back to one.
                constexpr ImGuiColorEditFlags emissiveFlags = ImGuiColorEditFlags_HDR | ImGuiColorEditFlags_Float | ImGuiColorEditFlags_NoPicker | ImGuiColorEditFlags_NoOptions;
                if ( Util::colourInput3( _parent, "[Emissive]", emissive, readOnly, emissiveFlags, [material]( const FColour3& col )
                                         {
                                             material->properties().emissive( FColour3{ std::max( col.r, 0.f ), std::max( col.g, 0.f ), std::max( col.b, 0.f ) } ); return true;
                                         }, undoOwnerGUID ) )
                {
                    ret = true;
                }
                                         ImGui::PopItemWidth();
                                         if ( multipliesTexture && ImGui::IsItemHovered( ImGuiHoveredFlags_AllowWhenDisabled ) )
                                         {
                                             ImGui::SetTooltip( "Multiplies the emissive texture" );
                                             skipAutoTooltip( true );
                                         }
                                         {
                                             // Live edits still scale through a floor so tinted colours stay recoverable while dragging,
                                             // but undo/redo must restore the full emissive colour (strength 0 → 1e-4 would not).
                                             F32 emissiveStrength = std::max( { emissive.r, emissive.g, emissive.b } );
                                             const FColour3 colourBefore = material->properties().emissive();
                                             const ImGuiInputTextFlags strengthFlags = readOnly ? ImGuiInputTextFlags_ReadOnly : ImGuiInputTextFlags{ 0 };
                                             ImGui::PushItemWidth( 175 );
                                             const Util::DrawReturnValue strengthEdit =
                                                 Util::DrawVec<F32, 1, false>( ImGuiDataType_Float,
                                                                              "Emissive strength",
                                                                              Util::FieldLabels,
                                                                              &emissiveStrength,
                                                                              strengthFlags,
                                                                              1.f,
                                                                              0.f,
                                                                              0.f,
                                                                              0.1f,
                                                                              10.f );
                                             ImGui::PopItemWidth();
                                             if ( !readOnly )
                                             {
                                                 if ( strengthEdit.wasChanged || strengthEdit.wasReset )
                                                 {
                                                     material->properties().emissive( WithEmissiveStrength( colourBefore, emissiveStrength ) );
                                                 }

                                                 const FColour3 colourAfter = material->properties().emissive();
                                                 NO_DESTROY static PropertyEditState<FColour3> emissiveStrengthEdits;
                                                 RecordPropertyEdits(
                                                     emissiveStrengthEdits,
                                                     strengthEdit.activatedItem,
                                                     strengthEdit.deactivatedItem,
                                                     strengthEdit.wasDeactivatedAfterEdit,
                                                     strengthEdit.wasReset,
                                                     colourBefore,
                                                     colourAfter,
                                                     [this, material, undoOwnerGUID]( const FColour3& oldColour, const FColour3& newColour )
                                                     {
                                                         if ( COMPARE( oldColour, newColour ) )
                                                         {
                                                             return;
                                                         }
                                                         UndoEntry<FColour3> undo{};
                                                         undo._type = PushConstantType::FCOLOUR3;
                                                         undo._name = "Emissive strength";
                                                         undo._oldVal = oldColour;
                                                         undo._newVal = newColour;
                                                         undo._ownerGUID = undoOwnerGUID;
                                                         undo._dataSetter = [material]( const FColour3& colour )
                                                         {
                                                             material->properties().emissive( colour );
                                                         };
                                                         _parent.registerUndoEntry( undo );
                                                     } );
                                                 ret = strengthEdit.wasChanged || ret;
                                             }
                                             if ( ImGui::IsItemHovered( ImGuiHoveredFlags_AllowWhenDisabled ) )
                                             {
                                                 ImGui::SetTooltip( "Brightest channel of the emissive colour. Changing it scales the colour" );
                                                 skipAutoTooltip( true );
                                             }
                                         }
                                         applyAllButton( id, readOnly, *material, []( const Material& baseMaterial, Material* matInstance )
                                                         {
                                                             matInstance->properties().emissive( baseMaterial.properties().emissive() );
                                                         } );
                                         if ( PreviewTextureButton( id, texture, !fromTexture ) )
                                         {
                                             _previewTexture = texture;
                                         }
                                         ImGui::Separator();
            }
            { //Ambient
                ImGui::Separator();
                ImGui::PushItemWidth( 250 );
                FColour3 ambient = material->getAmbient( fromTexture, texture );
                EditorComponentField ambientField = {};
                ambientField._name = "[Ambient]";
                ambientField._basicType = PushConstantType::FCOLOUR3;
                ambientField._type = EditorComponentFieldType::PUSH_TYPE;
                ambientField._readOnly = readOnly;
                ambientField._data = &ambient;
                ambientField._undoOwnerGUID = undoOwnerGUID;
                ambientField._dataGetter = [material]( void* dataOut, [[maybe_unused]] void* user_data )
                {
                    *static_cast<FColour3*>(dataOut) = material->properties().ambient();
                };
                ambientField._dataSetter = [material]( const void* colour, [[maybe_unused]] void* user_data )
                {
                    material->properties().ambient( *static_cast<const FColour3*>(colour) );
                };
                if ( Util::colourInput3( _parent, ambientField ) )
                {
                    ret = true;
                }
                                         ImGui::PopItemWidth();
                                         if ( fromTexture && ImGui::IsItemHovered( ImGuiHoveredFlags_AllowWhenDisabled ) )
                                         {
                                             ImGui::SetTooltip( "Control managed by application (e.g. is overriden by a texture)" );
                                             skipAutoTooltip( true );
                                         }
                                         applyAllButton( id, readOnly, *material, []( const Material& baseMaterial, Material* matInstance )
                                                         {
                                                             matInstance->properties().ambient( baseMaterial.properties().ambient() );
                                                         } );
                                         if ( PreviewTextureButton( id, texture, !fromTexture ) )
                                         {
                                             _previewTexture = texture;
                                         }
                                         ImGui::Separator();
            }
            if ( material->properties().shadingMode() == ShadingMode::PBR_SG )
            {
                FColour3 specular = material->getSpecular( fromTexture, texture );
                F32 glossiness = material->properties().specGloss().y;

                { // Glossiness
                    EditorComponentField tempField = {};
                    tempField._name = "Glossiness";
                    tempField._tooltip = "Multiplies the alpha channel of the specular texture. Roughness is 1 - glossiness.";
                    tempField._basicType = PushConstantType::FLOAT;
                    tempField._type = EditorComponentFieldType::SLIDER_TYPE;
                    tempField._readOnly = readOnly;
                    tempField._data = &glossiness;
                    tempField._range = { 0.0f, 1.0f };
                    tempField._undoOwnerGUID = undoOwnerGUID;
                    tempField._dataGetter = [material]( void* dataOut, [[maybe_unused]] void* user_data )
                    {
                        *static_cast<F32*>(dataOut) = material->properties().specGloss().y;
                    };
                    tempField._dataSetter = [material]( const void* g, [[maybe_unused]] void* user_data)
                    {
                        Material::SpecularGlossiness specGloss = material->properties().specGloss();
                        specGloss.y = *static_cast<const F32*>(g);
                        material->properties().specGloss( specGloss );
                    };

                    ImGui::PushItemWidth( 175 );
                    ret = processBasicField( tempField ) || ret;
                    ImGui::PopItemWidth();
                    ImGui::SameLine();
                    applyAllButton( id, readOnly, *material, []( const Material& baseMaterial, Material* matInstance )
                                    {
                                        matInstance->properties().specGloss( baseMaterial.properties().specGloss() );
                                    } );
                }
                { //Specular colour
                    ImGui::Separator();
                    ImGui::PushItemWidth( 250 );
                    EditorComponentField specularField = {};
                    specularField._name = "[Specular]";
                    specularField._basicType = PushConstantType::FCOLOUR3;
                    specularField._type = EditorComponentFieldType::PUSH_TYPE;
                    const bool specularReplaced = material->textureReplacesFactor( TextureSlot::SPECULAR );
                    specularField._readOnly = specularReplaced || readOnly;
                    specularField._data = &specular;
                    specularField._undoOwnerGUID = undoOwnerGUID;
                    specularField._dataGetter = [material]( void* dataOut, [[maybe_unused]] void* user_data )
                    {
                        *static_cast<FColour3*>(dataOut) = material->properties().specular();
                    };
                    specularField._dataSetter = [material]( const void* col, [[maybe_unused]] void* user_data )
                    {
                        material->properties().specular( *static_cast<const FColour3*>(col) );
                    };
                    if ( Util::colourInput3( _parent, specularField ) )
                    {
                        ret = true;
                    }
                                             ImGui::PopItemWidth();
                                             if ( fromTexture && ImGui::IsItemHovered( ImGuiHoveredFlags_AllowWhenDisabled ) )
                                             {
                                                 ImGui::SetTooltip( specularReplaced ? "Replaced by the specular texture" : "Combined with the specular texture by its texture operation" );
                                             }
                                             applyAllButton( id, specularReplaced || readOnly, *material, []( const Material& baseMaterial, Material* matInstance )
                                                             {
                                                                 matInstance->properties().specular( baseMaterial.properties().specular() );
                                                             } );
                                             if ( PreviewTextureButton( id, texture, !fromTexture ) )
                                             {
                                                 _previewTexture = texture;
                                             }
                                             skipAutoTooltip( true );
                                             ImGui::Separator();
                }
            }
            else
            {
                { // Metallic
                    ImGui::Separator();
                    F32 metallic = material->getMetallic( fromTexture, texture );
                    EditorComponentField tempField = {};
                    tempField._name = "Metallic";
                    tempField._basicType = PushConstantType::FLOAT;
                    tempField._type = EditorComponentFieldType::SLIDER_TYPE;
                    const bool metallicReplaced = material->textureReplacesFactor( TextureSlot::METALNESS );
                    tempField._readOnly = metallicReplaced || readOnly;
                    if ( fromTexture )
                    {
                        tempField._tooltip = metallicReplaced ? "Replaced by the bound texture" : "Still used by the shader with the bound texture";
                    }
                    tempField._data = &metallic;
                    tempField._range = { 0.0f, 1.0f };
                    tempField._undoOwnerGUID = undoOwnerGUID;
                    tempField._dataGetter = [material]( void* dataOut, [[maybe_unused]] void* user_data )
                    {
                        *static_cast<F32*>(dataOut) = material->properties().metallic();
                    };
                    tempField._dataSetter = [material]( const void* m, [[maybe_unused]] void* user_data)
                    {
                        material->properties().metallic( *static_cast<const F32*>(m) );
                    };

                    ImGui::PushItemWidth( 175 );
                    ret = processBasicField( tempField ) || ret;
                    ImGui::PopItemWidth();

                    ImGui::SameLine();
                    applyAllButton( id, metallicReplaced || readOnly, *material, []( const Material& baseMaterial, Material* matInstance )
                                    {
                                        matInstance->properties().metallic( baseMaterial.properties().metallic() );
                                    } );
                    if ( PreviewTextureButton( id, texture, !fromTexture ) )
                    {
                        _previewTexture = texture;
                    }
                    ImGui::Separator();
                }
                { // Roughness
                    ImGui::Separator();
                    F32 roughness = material->getRoughness( fromTexture, texture );
                    EditorComponentField tempField = {};
                    tempField._name = "Roughness";
                    tempField._basicType = PushConstantType::FLOAT;
                    tempField._type = EditorComponentFieldType::SLIDER_TYPE;
                    const bool roughnessReplaced = material->textureReplacesFactor( TextureSlot::ROUGHNESS );
                    tempField._readOnly = roughnessReplaced || readOnly;
                    if ( fromTexture )
                    {
                        tempField._tooltip = roughnessReplaced ? "Replaced by the bound texture" : "Still used by the shader with the bound texture";
                    }
                    tempField._data = &roughness;
                    tempField._range = { 0.0f, 1.0f };
                    tempField._undoOwnerGUID = undoOwnerGUID;
                    tempField._dataGetter = [material]( void* dataOut, [[maybe_unused]] void* user_data )
                    {
                        *static_cast<F32*>(dataOut) = material->properties().roughness();
                    };
                    tempField._dataSetter = [material]( const void* r, [[maybe_unused]] void* user_data)
                    {
                        material->properties().roughness( *static_cast<const F32*>(r) );
                    };
                    ImGui::PushItemWidth( 175 );
                    ret = processBasicField( tempField ) || ret;
                    ImGui::PopItemWidth();
                    ImGui::SameLine();
                    applyAllButton( id, roughnessReplaced || readOnly, *material, []( const Material& baseMaterial, Material* matInstance )
                                    {
                                        matInstance->properties().roughness( baseMaterial.properties().roughness() );
                                    } );
                    if ( PreviewTextureButton( id, texture, !fromTexture ) )
                    {
                        _previewTexture = texture;
                    }
                    ImGui::Separator();
                }
            }
            { // Occlusion
                ImGui::Separator();
                F32 occlusion = material->getOcclusion( fromTexture, texture );
                EditorComponentField tempField = {};
                tempField._name = "Occlusion";
                tempField._basicType = PushConstantType::FLOAT;
                tempField._type = EditorComponentFieldType::SLIDER_TYPE;
                const bool occlusionReplaced = material->textureReplacesFactor( TextureSlot::OCCLUSION );
                // Set when the material's owner keeps something other than an occlusion map in the slot
                const char* occlusionSlotLabel = material->getTextureInfo( TextureSlot::OCCLUSION )._label;
                tempField._readOnly = occlusionReplaced || readOnly;
                if ( fromTexture )
                {
                    tempField._tooltip = occlusionSlotLabel != nullptr ? "The bound texture is not an occlusion map"
                                       : occlusionReplaced             ? "Replaced by the bound texture"
                                                                       : "Still used by the shader with the bound texture";
                }
                tempField._data = &occlusion;
                tempField._range = { 0.0f, 1.0f };
                tempField._undoOwnerGUID = undoOwnerGUID;
                tempField._dataGetter = [material]( void* dataOut, [[maybe_unused]] void* user_data )
                {
                    *static_cast<F32*>(dataOut) = material->properties().occlusion();
                };
                tempField._dataSetter = [material]( const void* m, [[maybe_unused]] void* user_data)
                {
                    material->properties().occlusion( *static_cast<const F32*>(m) );
                };

                ImGui::PushItemWidth( 175 );
                ret = processBasicField( tempField ) || ret;
                ImGui::PopItemWidth();

                ImGui::SameLine();
                applyAllButton( id, occlusionReplaced || readOnly, *material, []( const Material& baseMaterial, Material* matInstance )
                                {
                                    matInstance->properties().occlusion( baseMaterial.properties().occlusion() );
                                } );
                if ( PreviewTextureButton( id, texture, !fromTexture ) )
                {
                    _previewTexture = texture;
                }
                if ( fromTexture && occlusionSlotLabel != nullptr )
                {
                    ImGui::TextDisabled( "Occlusion slot holds: %s", occlusionSlotLabel );
                }
                ImGui::Separator();
            }
            { // Parallax
                ImGui::Separator();
                const BumpMethod current = material->properties().bumpMethod();
                ImGui::BeginDisabled( readOnly );
                const char* preview = current == BumpMethod::PARALLAX ? "Legacy parallax (normal only)"
                                                                     : TypeUtil::BumpMethodToString( current );
                if ( ImGui::BeginCombo( "Bump method", preview ) )
                {
                    for ( const BumpMethod method : { BumpMethod::NONE, BumpMethod::NORMAL, BumpMethod::PARALLAX_OCCLUSION } )
                    {
                        if ( ImGui::Selectable( TypeUtil::BumpMethodToString( method ), current == method ) && current != method )
                        {
                            RegisterUndo<I32, false>( _parent,                         //editor
                                                      PushConstantType::INT,           //Type
                                                      to_I32( current ),               //oldVal
                                                      to_I32( method ),                //newVal
                                                      "Bump method",                   //name
                                                      [material]( const I32& value )   //dataSetter
                                                      {
                                                          material->properties().bumpMethod( static_cast<BumpMethod>( value ) );
                                                      },
                                                      undoOwnerGUID );                 //ownerGUID
                            material->properties().bumpMethod( method );
                            ret = true;
                        }
                    }
                    ImGui::EndCombo();
                }
                ImGui::EndDisabled();
                ImGui::SameLine();
                ret = applyAllButton( id, readOnly, *material, []( const Material& base, Material* instance )
                {
                    instance->properties().bumpMethod( base.properties().bumpMethod() );
                } ) || ret;
                const Handle<Texture> heightMap = material->getTexture( TextureSlot::HEIGHTMAP );
                if ( heightMap != INVALID_HANDLE<Texture> )
                {
                    if ( ImGui::Button( "Preview height map" ) )
                    {
                        _previewTexture = heightMap;
                    }
                }
                else if ( current == BumpMethod::PARALLAX_OCCLUSION )
                {
                    ImGui::TextDisabled( "No height map. Parallax is inactive." );
                }
                F32 parallax = material->properties().parallaxFactor();
                EditorComponentField tempField = {};
                tempField._name = "Parallax";
                tempField._basicType = PushConstantType::FLOAT;
                tempField._type = EditorComponentFieldType::SLIDER_TYPE;
                tempField._readOnly = readOnly;
                tempField._data = &parallax;
                tempField._range = { 0.0f, 0.2f };
                tempField._undoOwnerGUID = undoOwnerGUID;
                tempField._dataGetter = [material]( void* dataOut, [[maybe_unused]] void* user_data )
                {
                    *static_cast<F32*>(dataOut) = material->properties().parallaxFactor();
                };
                tempField._dataSetter = [material]( const void* p, [[maybe_unused]] void* user_data)
                {
                    material->properties().parallaxFactor( *static_cast<const F32*>(p) );
                };
                ImGui::PushItemWidth( 175 );
                ret = processBasicField( tempField ) || ret;
                ImGui::PopItemWidth();
                ImGui::SameLine();
                applyAllButton( id, readOnly, *material, []( const Material& baseMaterial, Material* matInstance )
                                {
                                    matInstance->properties().parallaxFactor( baseMaterial.properties().parallaxFactor() );
                                } );
                ImGui::Separator();
            }
            {
                using Setter = void ( Material::Properties::* )( bool ) noexcept;
                const auto reliefOption = [this, material, readOnly, undoOwnerGUID, &ret, &id, &applyAllButton]( const char* label, bool enabled, Setter set )
                {
                    ImGui::PushID( label );
                    ImGui::BeginDisabled( readOnly );
                    if ( ImGui::Checkbox( label, &enabled ) )
                    {
                        RegisterUndo<bool, false>( _parent,                            //editor
                                                   PushConstantType::BOOL,             //Type
                                                   !enabled,                           //oldVal
                                                   enabled,                            //newVal
                                                   label,                              //name
                                                   [material, set]( const bool& value )//dataSetter
                                                   {
                                                       ( material->properties().*set )( value );
                                                   },
                                                   undoOwnerGUID );                    //ownerGUID
                        ( material->properties().*set )( enabled );
                        ret = true;
                    }
                    ImGui::EndDisabled();
                    ImGui::SameLine();
                    ret = applyAllButton( id, readOnly, *material, [set, enabled]( const Material&, Material* instance )
                    {
                        ( instance->properties().*set )( enabled );
                    } ) || ret;
                    ImGui::PopID();
                };
                reliefOption( "Directional parallax shadows", material->properties().parallaxSelfShadow(),
                              &Material::Properties::parallaxSelfShadow );
                reliefOption( "Parallax depth offset", material->properties().parallaxDepthOffset(),
                              &Material::Properties::parallaxDepthOffset );
                reliefOption( "Clip parallax at UV edges", material->properties().parallaxClipUV(),
                              &Material::Properties::parallaxClipUV );
                reliefOption( "Clip curved silhouettes", material->properties().parallaxCurvature(),
                              &Material::Properties::parallaxCurvature );
                ImGui::Separator();
            }
            { // Imported factors: glTF normal scale, occlusion strength, alpha cutoff, transmission, specular and IOR
                using Getter = F32 ( * )( const Material& );
                using Setter = void ( * )( Material&, F32 );
                const auto factorField = [&]( const char* name, const char* tooltip, const EditorComponentFieldType type, const float2 range, const Getter get, const Setter set )
                {
                    F32 value = get( *material );
                    EditorComponentField tempField = {};
                    tempField._name = name;
                    tempField._tooltip = tooltip;
                    tempField._basicType = PushConstantType::FLOAT;
                    tempField._type = type;
                    tempField._readOnly = readOnly;
                    tempField._data = &value;
                    tempField._range = range;
                    tempField._undoOwnerGUID = undoOwnerGUID;
                    tempField._dataGetter = [material, get]( void* dataOut, [[maybe_unused]] void* user_data )
                    {
                        *static_cast<F32*>( dataOut ) = get( *material );
                    };
                    tempField._dataSetter = [material, set]( const void* p, [[maybe_unused]] void* user_data )
                    {
                        set( *material, *static_cast<const F32*>( p ) );
                    };
                    ImGui::PushItemWidth( 175 );
                    ret = processBasicField( tempField ) || ret;
                    ImGui::PopItemWidth();
                    ImGui::SameLine();
                    ret = applyAllButton( id, readOnly, *material, [get, set]( const Material& baseMaterial, Material* matInstance )
                                          {
                                              set( *matInstance, get( baseMaterial ) );
                                          } ) || ret;
                };

                factorField( "Normal Scale", "Scales the X and Y of the sampled normal map (glTF normalTexture.scale). Negative values flip the bumps.",
                             EditorComponentFieldType::PUSH_TYPE, { 0.f, 0.f },
                             []( const Material& mat ) { return mat.properties().normalScale(); },
                             []( Material& mat, const F32 value ) { mat.properties().normalScale( value ); } );
                factorField( "Occlusion Strength", "How much of the occlusion map is applied (glTF occlusionTexture.strength).",
                             EditorComponentFieldType::SLIDER_TYPE, { 0.f, 1.f },
                             []( const Material& mat ) { return mat.properties().occlusionStrength(); },
                             []( Material& mat, const F32 value ) { mat.properties().occlusionStrength( value ); } );
                factorField( "Alpha Cutoff", "Alpha-tested texels below this alpha are cut away (glTF alphaCutoff).",
                             EditorComponentFieldType::SLIDER_TYPE, { 0.f, 1.f },
                             []( const Material& mat ) { return mat.properties().alphaCutoff(); },
                             []( Material& mat, const F32 value ) { mat.properties().alphaCutoff( value ); } );
                factorField( "Transmission", "Share of light that passes through the surface (glTF KHR_materials_transmission). Above 0 the material blends, tinted by its base colour, without refraction. With transparency off, the surface's own alpha stays ignored.",
                             EditorComponentFieldType::SLIDER_TYPE, { 0.f, 1.f },
                             []( const Material& mat ) { return mat.properties().transmission(); },
                             []( Material& mat, const F32 value ) { mat.properties().transmission( value ); } );
                factorField( "Specular Factor", "Strength of a dielectric's specular reflection, and its F90 (glTF KHR_materials_specular specularFactor).",
                             EditorComponentFieldType::SLIDER_TYPE, { 0.f, 1.f },
                             []( const Material& mat ) { return mat.properties().dielectricSpecular()._factor; },
                             []( Material& mat, const F32 value )
                             {
                                 MaterialExtensions::DielectricSpecular specular = mat.properties().dielectricSpecular();
                                 specular._factor = value;
                                 mat.properties().dielectricSpecular( specular );
                             } );
                factorField( "IOR", "Index of refraction: sets a dielectric's reflectance at normal incidence, 0.04 at 1.5 (glTF KHR_materials_ior).",
                             EditorComponentFieldType::PUSH_TYPE, { 0.f, 0.f },
                             []( const Material& mat ) { return mat.properties().dielectricSpecular()._ior; },
                             []( Material& mat, const F32 value )
                             {
                                 MaterialExtensions::DielectricSpecular specular = mat.properties().dielectricSpecular();
                                 specular._ior = value;
                                 mat.properties().dielectricSpecular( specular );
                             } );
                {
                    ImGui::PushItemWidth( 250 );
                    // The glTF specular colour may exceed one; the F0 it tints is clamped to one in the shader
                    FColour3 specularColour = material->properties().dielectricSpecular()._colour;
                    constexpr ImGuiColorEditFlags specularColourFlags = ImGuiColorEditFlags_HDR | ImGuiColorEditFlags_Float | ImGuiColorEditFlags_NoPicker | ImGuiColorEditFlags_NoOptions;
                    if ( Util::colourInput3( _parent, "[Specular Colour]", specularColour, readOnly, specularColourFlags, [material]( const FColour3& col )
                                             {
                                                 MaterialExtensions::DielectricSpecular specular = material->properties().dielectricSpecular();
                                                 specular._colour = col;
                                                 material->properties().dielectricSpecular( specular );
                                                 return true;
                                             }, undoOwnerGUID ) )
                    {
                        ret = true;
                    }
                    ImGui::PopItemWidth();
                    ImGui::SameLine();
                    ret = applyAllButton( id, readOnly, *material, []( const Material& baseMaterial, Material* matInstance )
                                          {
                                              MaterialExtensions::DielectricSpecular specular = matInstance->properties().dielectricSpecular();
                                              specular._colour = baseMaterial.properties().dielectricSpecular()._colour;
                                              matInstance->properties().dielectricSpecular( specular );
                                          } ) || ret;
                }
                ImGui::Separator();
            }
            { // Texture operations
                constexpr const char* const names[] = {
                    "Tex operation [Albedo - Tex0]",
                    "Tex operation [(Albedo*Tex0) - Tex1]",
                    "Tex operation [SpecColour - SpecMap]"
                };

                static UndoEntry<I32> opUndo = {};
                for ( U8 i = 0; i < 3; ++i )
                {
                    const TextureSlot targetTex = i == 0 ? TextureSlot::UNIT0
                        : i == 1 ? TextureSlot::UNIT1
                        : TextureSlot::SPECULAR;

                    const bool hasTexture = material->getTexture( targetTex ) != INVALID_HANDLE<Texture>;

                    ImGui::PushID( 4321234 + id++ );
                    if ( !hasTexture )
                    {
                        ImGui::BeginDisabled();
                    }
                    const TextureOperation crtOp = material->getTextureInfo( targetTex )._operation;
                    ImGui::Text( names[i] );
                    if ( ImGui::BeginCombo( "", TypeUtil::TextureOperationToString( crtOp ), ImGuiComboFlags_PopupAlignLeft ) )
                    {
                        for ( U8 n = 0; n < to_U8( TextureOperation::COUNT ); ++n )
                        {
                            const TextureOperation op = static_cast<TextureOperation>(n);
                            const bool isSelected = op == crtOp;

                            if ( ImGui::Selectable( TypeUtil::TextureOperationToString( op ), isSelected ) )
                            {

                                opUndo._type = PushConstantType::INT;
                                opUndo._name = "Tex Operation " + Util::to_string( i );
                                opUndo._oldVal = to_I32( crtOp );
                                opUndo._newVal = to_I32( op );
                                opUndo._ownerGUID = undoOwnerGUID;
                                opUndo._dataSetter = [material, targetTex]( const I32& data )
                                {
                                    material->setTextureOperation( targetTex, static_cast<TextureOperation>(data) );
                                };
                                _context.editor().registerUndoEntry( opUndo );
                                material->setTextureOperation( targetTex, op );
                            }
                            if ( isSelected )
                            {
                                ImGui::SetItemDefaultFocus();
                            }
                        }
                        ImGui::EndCombo();
                    }
                    applyAllButton( id, readOnly, *material, [targetTex]( const Material& baseMaterial, Material* matInstance )
                                    {
                                        matInstance->setTextureOperation( targetTex, baseMaterial.getTextureInfo( targetTex )._operation );
                                    } );
                    if ( !hasTexture )
                    {
                        ImGui::EndDisabled();
                        if ( ImGui::IsItemHovered() )
                        {
                            ImGui::SetTooltip( "Insuficient input textures for this operation!" );
                            skipAutoTooltip( true );
                        }
                    }
                    ImGui::PopID();
                }

                ImGui::Separator();
            }
            if ( ImGui::CollapsingHeader( "Texture UV mapping", ImGuiTreeNodeFlags_OpenOnArrow | ImGuiTreeNodeFlags_SpanAvailWidth ) )
            {
                bool anyTexture = false;
                for ( U8 slot = 0u; slot < to_U8( TextureSlot::COUNT ); ++slot )
                {
                    const TextureSlot textureSlot = static_cast<TextureSlot>(slot);
                    if ( material->getTexture( textureSlot ) == INVALID_HANDLE<Texture> )
                    {
                        continue;
                    }
                    anyTexture = true;
                    const Material::TextureInfo& info = material->getTextureInfo( textureSlot );
                    const UVTransform& transform = info._uvTransform;
                    if ( transform.isIdentity() )
                    {
                        ImGui::Text( "%s: UV set %d", material->textureSlotName( textureSlot ), to_I32( info._uvSet ) );
                    }
                    else
                    {
                        ImGui::Text( "%s: UV set %d, offset (%.4f, %.4f), scale (%.4f, %.4f), rotation %.3f deg",
                                     material->textureSlotName( textureSlot ),
                                     to_I32( info._uvSet ),
                                     transform._offset.x, transform._offset.y,
                                     transform._scale.x, transform._scale.y,
                                     to_D64( RotationDegrees( transform ) ) );
                    }
                }
                if ( !anyTexture )
                {
                    ImGui::Text( "No textures" );
                }
                ImGui::Separator();
            }
            bool ignoreTexAlpha = material->properties().overrides().ignoreTexDiffuseAlpha();
            bool doubleSided = material->properties().doubleSided();
            RefractorType refractorType = material->properties().refractorType();
            ReflectorType reflectorType = material->properties().reflectorType();

            ImGui::Text( "[Double Sided]" ); ImGui::SameLine();
            if ( ImGui::ToggleButton( "[Double Sided]", &doubleSided ) && !readOnly )
            {
                RegisterUndo<bool, false>( _parent, PushConstantType::BOOL, !doubleSided, doubleSided, "DoubleSided", [material]( const bool& oldVal )
                                           {
                                               material->properties().doubleSided( oldVal );
                                           }, undoOwnerGUID );
                material->properties().doubleSided( doubleSided );
                ret = true;
            }
            applyAllButton( id, readOnly, *material, []( const Material& baseMaterial, Material* matInstance )
                            {
                                matInstance->properties().doubleSided( baseMaterial.properties().doubleSided() );
                            } );
            {
                // Undo values carry the mask in the low byte and whether it was authored in bit 8, so undoing an edit
                // of an inherited mask makes it inherited again instead of saving it as an explicit opt-in.
                constexpr U32 decalMaskAuthoredBit = 1u << 8u;
                const U32 decalMask = material->properties().decalLayerMask();
                const bool decalMaskAuthored = material->properties().decalLayerMaskAuthored();
                U32 newDecalMask = decalMask;
                ImGui::Text( "[Decal layers]" );
                for ( U8 layer = 0u; layer < 8u; ++layer )
                {
                    ImGui::SameLine();
                    ImGui::PushID( layer );
                    bool accepted = (newDecalMask & (1u << layer)) != 0u;
                    if ( ImGui::Checkbox( "##decalLayer", &accepted ) )
                    {
                        const U32 previousDecalMask = newDecalMask;
                        newDecalMask = accepted ? (newDecalMask | (1u << layer)) : (newDecalMask & ~(1u << layer));
                        if ( !readOnly )
                        {
                            // Keyboard activation reports the toggle on key-down while the item stays active, so
                            // RegisterUndo's IsItemDeactivatedAfterEdit path would drop it; record the change directly.
                            UndoEntry<U32> undo = {};
                            undo._type = PushConstantType::UINT;
                            undo._name = "Decal layers";
                            undo._oldVal = previousDecalMask | (decalMaskAuthored ? decalMaskAuthoredBit : 0u);
                            undo._newVal = newDecalMask | decalMaskAuthoredBit;
                            undo._ownerGUID = undoOwnerGUID;
                            undo._dataSetter = [material]( const U32& value )
                            {
                                if ( (value & decalMaskAuthoredBit) != 0u )
                                {
                                    material->properties().decalLayerMask( to_U8( value & 0xFFu ) );
                                }
                                else
                                {
                                    material->properties().inheritDecalLayerMask();
                                }
                            };
                            _parent.registerUndoEntry( undo );
                        }
                    }
                    if ( ImGui::IsItemHovered() )
                    {
                        ImGui::SetTooltip( "Accept decals that project onto layer %d", to_I32( layer ) );
                    }
                    ImGui::PopID();
                }
                if ( newDecalMask != decalMask && !readOnly )
                {
                    material->properties().decalLayerMask( to_U8( newDecalMask ) );
                    ret = true;
                }
                if ( applyAllButton( id, readOnly, *material, []( const Material& baseMaterial, Material* matInstance )
                                     {
                                         // An inherited mask stays inherited, so each instance keeps following its own skinning mode
                                         if ( baseMaterial.properties().decalLayerMaskAuthored() )
                                         {
                                             matInstance->properties().decalLayerMask( baseMaterial.properties().decalLayerMask() );
                                         }
                                         else
                                         {
                                             matInstance->properties().inheritDecalLayerMask();
                                         }
                                     } ) )
                {
                    ret = true;
                }
            }
            ImGui::Text( "[Ignore texture Alpha]" ); ImGui::SameLine();
            if ( ImGui::ToggleButton( "[Ignore texture Alpha]", &ignoreTexAlpha ) && !readOnly )
            {
                RegisterUndo<bool, false>( _parent, PushConstantType::BOOL, !ignoreTexAlpha, ignoreTexAlpha, "IgnoretextureAlpha", [material]( const bool& oldVal )
                                           {
                                               material->properties().ignoreTexDiffuseAlpha( oldVal );
                                           }, undoOwnerGUID );
                material->properties().ignoreTexDiffuseAlpha( ignoreTexAlpha );
                ret = true;
            }
            applyAllButton( id, readOnly, *material, []( const Material& baseMaterial, Material* matInstance )
                            {
                                matInstance->properties().ignoreTexDiffuseAlpha( baseMaterial.properties().overrides().ignoreTexDiffuseAlpha() );
                            } );
            bool alphaTested = material->properties().overrides().alphaTested();
            ImGui::Text( "[Alpha Tested]" ); ImGui::SameLine();
            if ( ImGui::ToggleButton( "[Alpha Tested]", &alphaTested ) && !readOnly )
            {
                // ToggleButton never marks the item edited, so the entry is registered directly.
                // Undoing back to the previous value also restores the content-driven mode the toggle ended.
                UndoEntry<bool> undo = {};
                undo._type = PushConstantType::BOOL;
                undo._name = "AlphaTested";
                undo._oldVal = !alphaTested;
                undo._newVal = alphaTested;
                undo._ownerGUID = undoOwnerGUID;
                undo._dataSetter = [material, previous = !alphaTested, wasFromContent = material->properties().overrides().alphaModeFromContent()]( const bool& value )
                {
                    material->properties().alphaTested( value );
                    if ( wasFromContent && value == previous )
                    {
                        material->properties().alphaModeFromContent( true );
                    }
                };
                _parent.registerUndoEntry( undo );
                material->properties().alphaTested( alphaTested );
                ret = true;
            }
            if ( ImGui::IsItemHovered() )
            {
                ImGui::SetTooltip( "Draw transparent texels as a depth-writing cutout instead of blending them.\nUse it for foliage and other binary alpha masks." );
            }
            applyAllButton( id, readOnly, *material, [alphaTestedValue = material->properties().overrides().alphaTested(),
                                                      fromContent = material->properties().overrides().alphaModeFromContent()]( const Material&, Material* matInstance )
                            {
                                // Read before writing: the selected material is one of the instances and alphaTested() ends content mode
                                if ( fromContent )
                                {
                                    matInstance->properties().alphaModeFromContent( true );
                                }
                                else
                                {
                                    matInstance->properties().alphaTested( alphaTestedValue );
                                }
                            } );
            bool specularAntiAliasing = material->properties().specularAntiAliasing();
            ImGui::Text( "[Specular Anti-Aliasing]" ); ImGui::SameLine();
            if ( ImGui::ToggleButton( "[Specular Anti-Aliasing]", &specularAntiAliasing ) && !readOnly )
            {
                // ToggleButton uses InvisibleButton and never marks the item edited, so RegisterUndo's
                // IsItemDeactivatedAfterEdit path would skip this change.
                UndoEntry<bool> undo = {};
                undo._type = PushConstantType::BOOL;
                undo._name = "SpecularAntiAliasing";
                undo._oldVal = !specularAntiAliasing;
                undo._newVal = specularAntiAliasing;
                undo._ownerGUID = undoOwnerGUID;
                undo._dataSetter = [material]( const bool& oldVal )
                {
                    material->properties().specularAntiAliasing( oldVal );
                };
                _parent.registerUndoEntry( undo );
                material->properties().specularAntiAliasing( specularAntiAliasing );
                ret = true;
            }
            if ( ImGui::IsItemHovered() )
            {
                ImGui::SetTooltip( "Widen roughness where the surface curves quickly across a pixel, so small highlights do not flicker.\nIt also softens mirror-like surfaces: use it for thin, small or distant shiny geometry." );
            }
            if ( applyAllButton( id, readOnly, *material, []( const Material& baseMaterial, Material* matInstance )
                                 {
                                     matInstance->properties().specularAntiAliasing( baseMaterial.properties().specularAntiAliasing() );
                                 } ) )
            {
                ret = true;
            }

            {
                static UndoEntry<I32> reflectUndo = {};
                const char* crtMode = TypeUtil::ReflectorTypeToString(reflectorType);
                if (ImGui::BeginCombo("Reflection Mode", crtMode, ImGuiComboFlags_PopupAlignLeft))
                {
                    for (U8 n = 0; n < to_U8(ReflectorType::COUNT); ++n)
                    {
                        const ReflectorType mode = static_cast<ReflectorType>(n);
                        const bool isSelected = reflectorType == mode;

                        if (ImGui::Selectable(TypeUtil::ReflectorTypeToString(mode), isSelected))
                        {
                            reflectUndo._type = PushConstantType::INT;
                            reflectUndo._name = "Reflect Type";
                            reflectUndo._oldVal = to_I32(reflectorType);
                            reflectUndo._newVal = to_I32(mode);
                            reflectUndo._ownerGUID = undoOwnerGUID;
                            reflectUndo._dataSetter = [material](const I32& data)
                            {
                                material->properties().reflectorType(static_cast<ReflectorType>(data));
                            };
                            _context.editor().registerUndoEntry(reflectUndo);

                            reflectorType = mode;
                            material->properties().reflectorType(mode);
                            ret = true;
                        }
                        if (isSelected)
                        {
                            ImGui::SetItemDefaultFocus();
                        }
                    }
                    ImGui::EndCombo();
                }
                applyAllButton(id, readOnly, *material, [](const Material& baseMaterial, Material* matInstance)
                {
                    matInstance->properties().reflectorType(baseMaterial.properties().reflectorType());
                });
            }
            {
                static UndoEntry<I32> refractUndo = {};
                const char* crtMode = TypeUtil::RefractorTypeToString(refractorType);
                if (ImGui::BeginCombo("Refraction Mode", crtMode, ImGuiComboFlags_PopupAlignLeft))
                {
                    for (U8 n = 0; n < to_U8(RefractorType::COUNT); ++n)
                    {
                        const RefractorType mode = static_cast<RefractorType>(n);
                        const bool isSelected = refractorType == mode;

                        if (ImGui::Selectable(TypeUtil::RefractorTypeToString(mode), isSelected))
                        {
                            refractUndo._type = PushConstantType::INT;
                            refractUndo._name = "Refract Type";
                            refractUndo._oldVal = to_I32(refractorType);
                            refractUndo._newVal = to_I32(mode);
                            refractUndo._ownerGUID = undoOwnerGUID;
                            refractUndo._dataSetter = [material](const I32& data)
                            {
                                material->properties().refractorType(static_cast<RefractorType>(data));
                            };
                            _context.editor().registerUndoEntry(refractUndo);

                            refractorType = mode;
                            material->properties().refractorType(mode);
                            ret = true;
                        }
                        if (isSelected)
                        {
                            ImGui::SetItemDefaultFocus();
                        }
                    }
                    ImGui::EndCombo();
                }

                applyAllButton( id, readOnly, *material, []( const Material& baseMaterial, Material* matInstance )
                {
                    matInstance->properties().refractorType( baseMaterial.properties().refractorType() );
                });
            }
        }
        ImGui::Separator();

        if ( readOnly )
        {
            ImGui::EndDisabled();
            ret = false;
        }
        return ret;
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
                ImGui::Text( name );
                ImGui::PopFont();
                if ( ImGui::IsItemHovered( ImGuiHoveredFlags_AllowWhenDisabled ) )
                {
                    if ( Util::IsPushedTooltip() )
                    {
                        ImGui::SetTooltip( Util::PushedToolTip() );
                    }
                    else
                    {
                        ImGui::SetTooltip( name );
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
                ImGui::Text( name );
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
