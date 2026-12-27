

#include "Headers/Gizmo.h"
#include "Editor/Headers/Utils.h"
#include "Editor/Headers/Editor.h"
#include "Managers/Headers/ProjectManager.h"
#include "Graphs/Headers/SceneGraphNode.h"
#include "ECS/Components/Headers/BoundsComponent.h"
#include "Rendering/Camera/Headers/Camera.h"

#include <imgui_internal.h>

DISABLE_MSVC_WARNING_PUSH(4505) //Unreferenced local function has been removed
#include <ImGuizmo.h>
DISABLE_MSVC_WARNING_POP()

namespace Divide
{
    namespace
    {
        constexpr U8 g_maxSelectedNodes = 12;
        using TransformCache = std::array<TransformValues, g_maxSelectedNodes + 1>;
        using AuthoredCache = std::array<AuthoredTransform, g_maxSelectedNodes + 1>;
        // GUIDs, resolved on replay, so an entry outliving its node (a Reset removes tool spawns) skips it
        using NodeCache = std::array<I64, g_maxSelectedNodes + 1>;
    }

    struct GizmoUndoState
    {
        AuthoredCache  _authored;
        TransformCache _values;
        NodeCache      _nodes;
        NodeCache      _parents;
        U32            _simulationRun{ 0u };
    };

    namespace
    {
        GizmoUndoState            g_undoState;
        UndoEntry<GizmoUndoState> g_undoEntry;

        [[nodiscard]] U32 TransformPartsFor( const ImGuizmo::OPERATION operation ) noexcept
        {
            switch ( operation )
            {
                case ImGuizmo::TRANSLATE:
                case ImGuizmo::TRANSLATE_X:
                case ImGuizmo::TRANSLATE_Y:
                case ImGuizmo::TRANSLATE_Z:
                    return to_base( TransformType::TRANSLATION );
                case ImGuizmo::SCALE:
                case ImGuizmo::SCALE_XU:
                case ImGuizmo::SCALE_X:
                case ImGuizmo::SCALE_YU:
                case ImGuizmo::SCALE_Y:
                case ImGuizmo::SCALE_ZU:
                case ImGuizmo::SCALE_Z:
                    return to_base( TransformType::SCALE );
                case ImGuizmo::ROTATE:
                case ImGuizmo::ROTATE_X:
                case ImGuizmo::ROTATE_Y:
                case ImGuizmo::ROTATE_Z:
                    return to_base( TransformType::ROTATION );
                default:
                    break;
            }

            return 0u;
        }
    }

    Gizmo::Gizmo( Editor& parent, ImGuiContext* targetContext, const F32 clipSpaceSize )
        : _parent( parent )
        , _imguiContext( targetContext )
        , _findNode( [this]( const I64 guid ) { return Attorney::EditorGizmo::FindSceneNode( _parent, guid ); } )
        , _clipSpaceSize(clipSpaceSize)
    {
        g_undoEntry._name = "Gizmo Manipulation";
        _selectedNodes.reserve( g_maxSelectedNodes );

        ScopedImGuiContext ctx(_imguiContext);
        ImGuizmo::SetGizmoSizeClipSpace(_clipSpaceSize);
    }

    Gizmo::~Gizmo()
    {
        _imguiContext = nullptr;
    }

    ImGuiContext& Gizmo::getContext() noexcept
    {
        DIVIDE_ASSERT( _imguiContext != nullptr );
        return *_imguiContext;
    }

    const ImGuiContext& Gizmo::getContext() const noexcept
    {
        DIVIDE_ASSERT( _imguiContext != nullptr );
        return *_imguiContext;
    }

    void Gizmo::enable( const bool state ) noexcept
    {
        _enabled = state;
    }

    void Gizmo::thickness( const F32 value ) noexcept
    {
        _thickness = value;
        updateDisplaySize();
    }

    void Gizmo::update( [[maybe_unused]] const U64 deltaTimeUS )
    {
        if ( _shouldRegisterUndo )
        {
            _parent.registerUndoEntry( g_undoEntry );
            _shouldRegisterUndo = false;
        }
    }

    void Gizmo::onResolutionChange(const SizeChangeParams& params) noexcept
    {
        onWindowSizeChange(params);
    }

    void Gizmo::onWindowSizeChange([[maybe_unused]] const SizeChangeParams& params) noexcept
    {
        updateDisplaySize();
    }

    void Gizmo::updateDisplaySize() noexcept
    {
        const DisplayWindow* mainWindow = static_cast<DisplayWindow*>(_imguiContext->Viewports[0]->PlatformHandle);
        const vec2<U16> size = mainWindow->getDimensions();
        if ( size.width == 0u || size.height == 0u )
        {
            return;
        }

        // ImGuizmo's line widths and click distances are fixed pixel counts, so they cover more of a smaller display
        ImGuiIO& io = _imguiContext->IO;
        io.DisplaySize = ImVec2( size.width / _thickness, size.height / _thickness );
        _imguiContext->Style.FontScaleMain = 1.f / _thickness;

        ScopedImGuiContext ctx(_imguiContext);
        ImGuizmo::SetRect( 0.f, 0.f, io.DisplaySize.x, io.DisplaySize.y );
    }

    void Gizmo::render( const Camera* camera, const Rect<I32>& targetViewport, GFX::CommandBuffer& bufferInOut, GFX::MemoryBarrierCommand& memCmdInOut )
    {
        if ( !isActive() )
        {
            return;
        }

        ImGuiIO& io = _imguiContext->IO;
        io.DisplayFramebufferScale = ImVec2( targetViewport.sizeX / io.DisplaySize.x, targetViewport.sizeY / io.DisplaySize.y );

        ScopedImGuiContext ctx(_imguiContext);
        manipulateSelection( *camera );
        Attorney::EditorGizmo::renderDrawList( _parent, ImGui::GetDrawData(), 1, targetViewport, bufferInOut, memCmdInOut);
    }

    void Gizmo::manipulateSelection( const Camera& camera )
    {
        const auto GetSnapValues = []( const TransformSettings& settings ) -> const F32*
        {
            if ( settings.useSnap )
            {
                if ( IsTranslationOperation( settings ) )
                {
                    return &settings.snapTranslation[0];
                }
                // ImGuizmo reads one rotation or scale snap value, so pass the selected axis's
                const size_t axis = settings.currentGizmoOperation == ImGuizmo::OPERATION::ROTATE_Y || settings.currentGizmoOperation == ImGuizmo::OPERATION::SCALE_Y ? 1u
                              : settings.currentGizmoOperation == ImGuizmo::OPERATION::ROTATE_Z || settings.currentGizmoOperation == ImGuizmo::OPERATION::SCALE_Z ? 2u
                              : 0u;
                if ( IsRotationOperation( settings ) )
                {
                    return &settings.snapRotation[axis];
                }
                else if ( IsScaleOperation( settings ) )
                {
                    return &settings.snapScale[axis];
                }
            }

            return nullptr;
        };

        ImGui::NewFrame();
        ImGuizmo::BeginFrame();

        const F32* viewMatrix = camera.viewMatrix();
        const F32* projectionMatrix = camera.projectionMatrix();

        const bool dirty = Manipulate( viewMatrix,
                                       projectionMatrix,
                                       _transformSettings.currentGizmoOperation,
                                       _transformSettings.currentGizmoMode,
                                       _workMatrix,
                                       _deltaMatrix,
                                       GetSnapValues( _transformSettings ) );
        // ImGuizmo does not report a move that repeats the previous frame's step
        const bool moved = IsTranslationOperation( _transformSettings ) && _deltaMatrix.getTranslation() != VECTOR3_ZERO;

        if ( !ImGuizmo::IsUsing() )
        {
            // Covers a drag whose button release never reached onMouseButtonReleased (e.g. while input was locked)
            finishManipulation();
        }
        else if ( dirty || moved )
        {
            ImGuizmo::DrawGrid(viewMatrix, projectionMatrix, _gridMatrix, 100.f);

            if ( !_wasUsed )
            {
                beginManipulation();
            }

            if ( _selectedNodes.size() == 1 )
            {
                renderSingleSelection();
            }
            else
            {
                renderMultipleSelections();
            }

        }

        ImGui::Render();
    }

    void Gizmo::beginManipulation()
    {
        // The selection can outlive many drags and other edits, so each drag undoes to the values it starts from
        for ( SelectedNode& node : _selectedNodes )
        {
            node._initialValues = node.tComp->getLocalValues();
        }
    }

    bool Gizmo::finishManipulation() noexcept
    {
        if ( !_wasUsed )
        {
            return false;
        }

        _shouldRegisterUndo = true;
        _wasUsed            = false;
        return true;
    }

    void Gizmo::applyTransforms( const SelectedNode& node, const float3& position, const vec3<Angle::DEGREES_F>& euler, const float3& scale )
    {
        bool updateGridMatrix = false;

        switch ( _transformSettings.currentGizmoOperation )
        {
            case ImGuizmo::TRANSLATE:   node.tComp->translate( position );    updateGridMatrix = true; break;
            case ImGuizmo::TRANSLATE_X: node.tComp->translateX( position.x ); updateGridMatrix = true; break;
            case ImGuizmo::TRANSLATE_Y: node.tComp->translateY( position.y ); updateGridMatrix = true; break;
            case ImGuizmo::TRANSLATE_Z: node.tComp->translateZ( position.z ); updateGridMatrix = true; break;
            case ImGuizmo::SCALE:       node.tComp->scale( Max( scale, float3( EPSILON_F32 ) ) );      break;
            case ImGuizmo::SCALE_XU:
            case ImGuizmo::SCALE_X:     node.tComp->scaleX( std::max( scale.x, EPSILON_F32 ) );        break;
            case ImGuizmo::SCALE_YU:
            case ImGuizmo::SCALE_Y:     node.tComp->scaleY( std::max( scale.y, EPSILON_F32 ) );        break;
            case ImGuizmo::SCALE_ZU:
            case ImGuizmo::SCALE_Z:     node.tComp->scaleZ( std::max( scale.z, EPSILON_F32 ) );        break;
            case ImGuizmo::ROTATE:      node.tComp->rotate(  euler );    updateGridMatrix = true;      break;
            case ImGuizmo::ROTATE_X:    node.tComp->rotateX( euler.x ); updateGridMatrix = true;       break;
            case ImGuizmo::ROTATE_Y:    node.tComp->rotateY( euler.y ); updateGridMatrix = true;       break;
            case ImGuizmo::ROTATE_Z:    node.tComp->rotateZ( euler.z ); updateGridMatrix = true;       break;

            default:
            case ImGuizmo::SCALEU:
            case ImGuizmo::BOUNDS:
            case ImGuizmo::UNIVERSAL:
            case ImGuizmo::ROTATE_SCREEN: break;
        }

        const U32 changedParts = TransformPartsFor( _transformSettings.currentGizmoOperation );
        if ( changedParts != 0u )
        {
            Attorney::EditorGizmo::OnNodeTransformEdited( _parent, *node.tComp->parentSGN(), changedParts );
        }

        if (updateGridMatrix)
        {
            _gridMatrix.set(node.tComp->getWorldPosition(), VECTOR3_UNIT, node.tComp->getWorldOrientation().getConjugate());
        }
    }

    void Gizmo::renderSingleSelection()
    {
        const SelectedNode& node = _selectedNodes.front();
        const SceneGraphNode& sgn  = *node.tComp->parentSGN();
        if ( !_wasUsed )
        {
            g_undoState._nodes.fill( -1 );
            g_undoState._parents.fill( -1 );
            g_undoState._values.back()   = node._initialValues;
            g_undoState._authored.back() = Attorney::EditorGizmo::GetAuthoredTransform( _parent, sgn );
            g_undoState._nodes.back()    = sgn.getGUID();
            g_undoState._parents.back()  = sgn.parent() != nullptr ? sgn.parent()->getGUID() : -1;
            g_undoState._simulationRun   = Attorney::EditorGizmo::SimulationRun( _parent );
            g_undoEntry._oldVal          = g_undoState;
        }

        static float3 position, euler, scale;
        ImGuizmo::DecomposeMatrixToComponents( _deltaMatrix, position._v, euler._v, scale._v );

        position = _localToWorldMatrix * position;

        applyTransforms( node, position, euler, scale );

        // Pending values: the write above is not resolved until the next transform update
        g_undoState._values.back()   = Attorney::TransformComponentGizmo::PendingLocalValues( *node.tComp );
        g_undoState._authored.back() = Attorney::EditorGizmo::GetAuthoredTransform( _parent, sgn );
        _wasUsed = true;

        g_undoState._simulationRun = Attorney::EditorGizmo::SimulationRun( _parent );
        g_undoEntry._newVal        = g_undoState;
        g_undoEntry._dataSetter = [this, changedParts = TransformPartsFor( _transformSettings.currentGizmoOperation )](
                                      const GizmoUndoState& data )
        {
            applyUndoState( data, changedParts );
        };
    }

    void Gizmo::applyUndoState( const GizmoUndoState& data, const U32 changedParts ) const
    {
        const bool fromDefaults = !Attorney::EditorGizmo::SimulationBaselineActive( _parent ) ||
                                  Attorney::EditorGizmo::SimulationRun( _parent ) != data._simulationRun;
        for ( size_t i = 0u; i < data._nodes.size(); ++i )
        {
            const SceneGraphNode* node  = _findNode( data._nodes[i] );
            TransformComponent*   tComp = node != nullptr ? node->get<TransformComponent>() : nullptr;
            if ( tComp == nullptr )
            {
                continue;
            }
            const I64 parentGUID = node->parent() != nullptr ? node->parent()->getGUID() : -1;
            if ( parentGUID != data._parents[i] )
            {
                continue;
            }

            // Only the operation's parts: the others may have changed since (a Stop restores them, for example)
            TransformValues values = Attorney::TransformComponentGizmo::PendingLocalValues( *tComp );
            CopyTransformParts( values, fromDefaults ? data._authored[i]._default : data._values[i], changedParts );
            tComp->setTransform( values );
            Attorney::EditorGizmo::OnNodeTransformRestored( _parent, *node, changedParts, data._authored[i] );
        }
    }

    void Gizmo::renderMultipleSelections()
    {
        //ToDo: This is still very buggy! -Ionut
        DIVIDE_ASSERT( _selectedNodes.front().tComp != nullptr );

        if ( !_wasUsed )
        {
            g_undoState._nodes.fill( -1 );
            g_undoState._parents.fill( -1 );
            U32 selectionCounter = 0u;
            for ( const SelectedNode& node : _selectedNodes )
            {
                const SceneGraphNode& sgn               = *node.tComp->parentSGN();
                g_undoState._values[selectionCounter]   = node._initialValues;
                g_undoState._authored[selectionCounter] = Attorney::EditorGizmo::GetAuthoredTransform( _parent, sgn );
                g_undoState._nodes[selectionCounter]    = sgn.getGUID();
                g_undoState._parents[selectionCounter]  = sgn.parent() != nullptr ? sgn.parent()->getGUID() : -1;
                if ( ++selectionCounter == g_maxSelectedNodes )
                {
                    break;
                }
            }

            g_undoState._simulationRun = Attorney::EditorGizmo::SimulationRun( _parent );
            g_undoEntry._oldVal        = g_undoState;
        }

        static float3 position, euler, scale;
        ImGuizmo::DecomposeMatrixToComponents( _deltaMatrix, position._v, euler._v, scale._v );
        position = (_localToWorldMatrix * float4( position, 1.f )).xyz;

        U32 selectionCounter = 0u;
        for ( const SelectedNode& node : _selectedNodes )
        {
            applyTransforms( node, position, euler, scale );

            g_undoState._values[selectionCounter] =
                Attorney::TransformComponentGizmo::PendingLocalValues( *node.tComp );
            g_undoState._authored[selectionCounter] =
                Attorney::EditorGizmo::GetAuthoredTransform( _parent, *node.tComp->parentSGN() );
            if ( ++selectionCounter == g_maxSelectedNodes )
            {
                break;
            }
        }
        _wasUsed = true;

        g_undoState._simulationRun = Attorney::EditorGizmo::SimulationRun( _parent );
        g_undoEntry._newVal        = g_undoState;
        g_undoEntry._dataSetter = [this, changedParts = TransformPartsFor( _transformSettings.currentGizmoOperation )](
                                      const GizmoUndoState& data )
        {
            applyUndoState( data, changedParts );
        };
    }

    void Gizmo::updateSelections()
    {
        if ( !_wasUsed )
        {
            // Undo restores these values, so they must follow the live transforms after resets and other external moves
            for ( SelectedNode& node : _selectedNodes )
            {
                node._initialValues = node.tComp->getLocalValues();
            }
        }
        updateSelectionsInternal();
    }

    void Gizmo::updateSelections( const std::span<SceneGraphNode* const> nodes )
    {
        _selectedNodes.resize( 0 );

        U32 selectionCounter = 0u;
        for ( const SceneGraphNode* node : nodes )
        {
            TransformComponent* tComp = node->get<TransformComponent>();
            if ( tComp != nullptr )
            {
                _selectedNodes.push_back( SelectedNode{ tComp, tComp->getLocalValues() } );
                if ( ++selectionCounter == g_maxSelectedNodes )
                {
                    break;
                }
            }
        }
        updateSelectionsInternal();
    }

    void Gizmo::updateSelectionsInternal()
    {
        _gridMatrix.identity();
        _workMatrix.identity();
        _localToWorldMatrix.identity();
        _deltaMatrix.identity();

        if (_selectedNodes.size() == 1u )
        {
            const TransformComponent* tComp = _selectedNodes.front().tComp;
            _workMatrix = tComp->getWorldMatrix();
        }
        else
        {
            BoundingBox nodesBB{};
            nodesBB.reset();
            for ( const SelectedNode& node : _selectedNodes )
            {
                const TransformComponent* tComp = node.tComp;
                const BoundsComponent* bComp = tComp->parentSGN()->get<BoundsComponent>();
                if ( bComp != nullptr )
                {
                    nodesBB.add( bComp->getBoundingSphere()._sphere.center );
                }
                else
                {
                    nodesBB.add( tComp->getWorldPosition() );
                }
            }

            _workMatrix.setScale( VECTOR3_UNIT );
            _workMatrix.setTranslation( nodesBB.getCenter() );
        }
    }

    void Gizmo::setTransformSettings( const TransformSettings& settings ) noexcept
    {
        _transformSettings = settings;
    }

    const TransformSettings& Gizmo::getTransformSettings() const noexcept
    {
        return _transformSettings;
    }

    void Gizmo::onSceneFocus( [[maybe_unused]] const bool state ) noexcept
    {
        // Focus moves when the button that ends a drag is released, so leave the drag for onMouseButtonReleased to finish
        ImGuiIO& io = _imguiContext->IO;
        io.KeyCtrl = io.KeyShift = io.KeyAlt = io.KeySuper = false;
    }

    void Gizmo::onKeyInternal(const Input::KeyEvent& arg, bool pressed)
    {
        ImGuiIO& io = _imguiContext->IO;

        if (arg._key == Input::KeyCode::KC_LCONTROL || arg._key == Input::KeyCode::KC_RCONTROL)
        {
            io.AddKeyEvent(ImGuiMod_Ctrl, pressed);
        }
        if (arg._key == Input::KeyCode::KC_LSHIFT || arg._key == Input::KeyCode::KC_RSHIFT)
        {
            io.AddKeyEvent(ImGuiMod_Shift, pressed);
        }
        if (arg._key == Input::KeyCode::KC_LMENU || arg._key == Input::KeyCode::KC_RMENU)
        {
            io.AddKeyEvent(ImGuiMod_Alt, pressed);
        }
        if (arg._key == Input::KeyCode::KC_LWIN || arg._key == Input::KeyCode::KC_RWIN)
        {
            io.AddKeyEvent(ImGuiMod_Super, pressed);
        }
        const ImGuiKey imguiKey = DivideKeyToImGuiKey(arg._key);
        io.AddKeyEvent(imguiKey, pressed);
        io.SetKeyEventNativeData(imguiKey, arg._sdlKey, arg._sdlScancode, arg._sdlScancode);
    }

    bool Gizmo::onKeyDown(Input::KeyEvent& argInOut)
    {
        if (!isActive())
        {
            return false;
        }

        onKeyInternal(argInOut, true);
        return false;
    }

    bool Gizmo::onKeyUp(Input::KeyEvent& argInOut)
    {
        if (!isActive())
        {
            return false;
        }

        onKeyInternal(argInOut, false);

        bool ret = false;
        if ( _imguiContext->IO.KeyCtrl )
        {
            TransformSettings settings = _parent.getTransformSettings();
            if (argInOut._key == Input::KeyCode::KC_T )
            {
                settings.currentGizmoOperation = ImGuizmo::TRANSLATE;
                ret = true;
            }
            else if (argInOut._key == Input::KeyCode::KC_R )
            {
                settings.currentGizmoOperation = ImGuizmo::ROTATE;
                ret = true;
            }
            else if (argInOut._key == Input::KeyCode::KC_S )
            {
                settings.currentGizmoOperation = ImGuizmo::SCALE;
                ret = true;
            }
            if ( ret )
            {
                _parent.setTransformSettings( settings );
            }
        }

        return ret;
    }

    bool Gizmo::onMouseButtonPressed( Input::MouseButtonEvent& argInOut ) noexcept
    {
        if ( argInOut.button() != Input::MouseButton::MB_Left )
        {
            return false;
        }

        // A drag still open here lost its release, so close it before the next one starts
        finishManipulation();
        return isHovered();
    }

    bool Gizmo::onMouseButtonReleased( Input::MouseButtonEvent& argInOut ) noexcept
    {
        return argInOut.button() == Input::MouseButton::MB_Left && finishManipulation();
    }

    bool Gizmo::needsMouse() const
    {
        if ( isActive() )
        {
            ScopedImGuiContext ctx(_imguiContext);
            return ImGuizmo::IsUsingAny() || ImGuizmo::IsOver();
        }

        return false;
    }

    bool Gizmo::isHovered() const noexcept
    {
        if ( isActive() )
        {
            ScopedImGuiContext ctx(_imguiContext);
            return ImGuizmo::IsOver();
        }

        return false;
    }

    bool Gizmo::isUsing() const noexcept
    {
        if (isActive())
        {
            ScopedImGuiContext ctx(_imguiContext);
            return ImGuizmo::IsUsingAny();
        }

        return false;
    }

    bool Gizmo::isEnabled() const noexcept
    {
        return _enabled;
    }

    bool Gizmo::isActive() const noexcept
    {
        return isEnabled() && !_selectedNodes.empty();
    }

} //namespace Divide
