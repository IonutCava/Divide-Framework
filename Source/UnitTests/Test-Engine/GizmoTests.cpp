// Copyright (c) 2026 DIVIDE-Studio

#include "UnitTests/unitTestCommon.h"

#include "Core/Headers/Application.h"
#include "Core/Headers/ByteBuffer.h"
#include "Core/Headers/Kernel.h"
#include "Core/Headers/PlatformContext.h"
#include "Core/Math/BoundingVolumes/Headers/BoundingBox.h"
#include "Editor/Headers/Editor.h"
#include "Editor/Widgets/Headers/Gizmo.h"
#include "Rendering/Camera/Headers/Camera.h"
#include "UnitTests/Test-Engine/KernelTestAccess.h"
#include "UnitTests/Test-Engine/TransformTestHelpers.h"
#include "Utility/Headers/XMLNode.h"

namespace Divide
{
    namespace Attorney
    {
        class GizmoTestAccess
        {
        public:
            static void Select( Gizmo& gizmoInOut, const vector<SceneGraphNode*>& nodes )
            {
                gizmoInOut.updateSelections( nodes );
            }

            static void SetOperation( Gizmo& gizmoInOut, const ImGuizmo::OPERATION operation )
            {
                TransformSettings settings = gizmoInOut.getTransformSettings();
                settings.currentGizmoOperation = operation;
                gizmoInOut.setTransformSettings( settings );
            }

            static void SetNodeFinder( Gizmo& gizmoInOut, DELEGATE_STD<SceneGraphNode*, I64> findNode )
            {
                gizmoInOut._findNode = MOV( findNode );
            }

            static void EnableSnap( Gizmo& gizmoInOut )
            {
                TransformSettings settings = gizmoInOut.getTransformSettings();
                settings.useSnap = true;
                gizmoInOut.setTransformSettings( settings );
            }

            [[nodiscard]] static float3 Centre( const Gizmo& gizmo )
            {
                return gizmo._workMatrix.getTranslation();
            }

            static void FocusScene( Gizmo& gizmoInOut )
            {
                gizmoInOut.onSceneFocus( true );
            }

            /// One editor frame: update, then draw
            static void RunFrame( Gizmo& gizmoInOut, const Camera& camera )
            {
                if ( !gizmoInOut.isUsing() )
                {
                    gizmoInOut.updateSelections();
                }
                gizmoInOut.update( 0u );
                gizmoInOut.manipulateSelection( camera );
            }
        };
    }

    namespace
    {
        using Attorney::GizmoTestAccess;
        using Attorney::TransformComponentTestAccess;
        using UnitTests::TransformOnlyNode;

        constexpr F32 VIEW_SIZE   = 1000.f;
        constexpr F32 VIEW_CENTRE = VIEW_SIZE * 0.5f;

        void CheckNear( const TransformValues& actual, const TransformValues& expected )
        {
            constexpr F32 TOLERANCE = 0.0001f;
            CHECK( actual._translation.compare( expected._translation, TOLERANCE ) );
            CHECK( actual._scale.compare( expected._scale, TOLERANCE ) );
            CHECK( actual._orientation.compare( expected._orientation, TOLERANCE ) );
        }

        [[nodiscard]] bool Differs( const TransformValues& lhs, const TransformValues& rhs )
        {
            constexpr F32 TOLERANCE = 0.01f;
            return !lhs._translation.compare( rhs._translation, TOLERANCE ) ||
                   !lhs._scale.compare( rhs._scale, TOLERANCE ) ||
                   !lhs._orientation.compare( rhs._orientation, TOLERANCE );
        }

        /// The transform that the next session gets from the saved scene state
        [[nodiscard]] TransformValues Reopened( PlatformContext& context, const TransformOnlyNode& node )
        {
            ByteBuffer state;
            REQUIRE( node.transform().saveCache( state ) );
            const TransformOnlyNode reopened{ context };
            REQUIRE( reopened.transform().loadCache( state ) );
            return TransformComponentTestAccess::PendingLocalValues( reopened.transform() );
        }

        void SaveScene( const TransformOnlyNode& node )
        {
            XML::Document file;
            node.transform().saveToXML( file.root() );
            TransformComponentTestAccess::EndFileWrite( node.transform(), true );
        }

        /// Drives a real gizmo through ImGui mouse input, in the order the editor forwards events
        class GizmoSession
        {
        public:
            explicit GizmoSession( Editor& editor )
                : _editor( editor )
                , _previousContext( ImGui::GetCurrentContext() )
                , _context( ImGui::CreateContext() )
                , _camera( "gizmo-test", Camera::Mode::STATIC )
            {
                ImGui::SetCurrentContext( _context );
                ImGuiIO& io = ImGui::GetIO();
                io.IniFilename  = nullptr;
                io.BackendFlags |= ImGuiBackendFlags_RendererHasTextures;
                io.DisplaySize  = ImVec2( VIEW_SIZE, VIEW_SIZE );

                _gizmo = std::make_unique<Gizmo>( _editor, _context, 0.3f );
                _gizmo->enable( true );
                ImGuizmo::SetRect( 0.f, 0.f, VIEW_SIZE, VIEW_SIZE );

                _camera.lookAt( float3{ 0.f, 0.f, 20.f }, float3{ 0.f, 0.f, 0.f }, float3{ 0.f, 1.f, 0.f } );
                _camera.setProjection( 1.f, 60.f, float2{ 0.1f, 100.f } );
                REQUIRE( _camera.updateLookAt() );
            }

            ~GizmoSession()
            {
                _gizmo.reset();
                ImGui::DestroyContext( _context );
                ImGui::SetCurrentContext( _previousContext );
            }

            GizmoSession( const GizmoSession& ) = delete;
            GizmoSession& operator=( const GizmoSession& ) = delete;

            [[nodiscard]] Gizmo& gizmo() const noexcept
            {
                return *_gizmo;
            }

            /// Stands in for the scene the nodes do not have
            void setSceneNodes( const vector<const TransformOnlyNode*>& nodes )
            {
                GizmoTestAccess::SetNodeFinder( *_gizmo, [nodes]( const I64 guid ) -> SceneGraphNode*
                {
                    const auto it = std::ranges::find_if( nodes, [guid]( const TransformOnlyNode* node ) { return node->node().getGUID() == guid; } );
                    return it != nodes.end() ? &(*it)->node() : nullptr;
                } );
            }

            void select( const std::span<const TransformOnlyNode* const> nodes )
            {
                _nodes.clear();
                vector<SceneGraphNode*> selection;
                for ( const TransformOnlyNode* node : nodes )
                {
                    _nodes.push_back( node );
                    selection.push_back( &node->node() );
                }
                resolve();
                GizmoTestAccess::Select( *_gizmo, selection );
                frame();
            }

            void setOperation( const ImGuizmo::OPERATION operation )
            {
                GizmoTestAccess::SetOperation( *_gizmo, operation );
                // ImGuizmo reports a rotation ring as hovered at its exact centre, where a drag cannot turn it
                _handleSearchOffset = operation == ImGuizmo::ROTATE_Z ? 40.f : 0.f;
            }

            void frame()
            {
                GizmoTestAccess::RunFrame( *_gizmo, _camera );
                resolve();
            }

            /// Presses on the handle nearest to the gizmo's centre along +X
            void press()
            {
                F32 x = projectedCentre() + _handleSearchOffset;
                for ( ; x < VIEW_SIZE; x += 4.f )
                {
                    moveTo( x );
                    if ( _gizmo->isHovered() )
                    {
                        break;
                    }
                }
                REQUIRE( _gizmo->isHovered() );
                ImGui::GetIO().AddMouseButtonEvent( 0, true );
                Input::MouseButtonEvent event = buttonEvent( Input::InputState::PRESSED );
                CHECK( _gizmo->onMouseButtonPressed( event ) );
                frame();
                REQUIRE( _gizmo->isUsing() );
            }

            void dragBy( const F32 pixelsX, const F32 pixelsY, const U32 steps = 4u )
            {
                const ImVec2 start = _mouse;
                for ( U32 i = 1u; i <= steps; ++i )
                {
                    const F32 factor = to_F32( i ) / steps;
                    moveTo( start.x + pixelsX * factor, start.y + pixelsY * factor );
                }
            }

            /// The editor updates focus from the released button before it forwards the release to the gizmo
            void release( const bool focusMovesToScene = false )
            {
                if ( focusMovesToScene )
                {
                    GizmoTestAccess::FocusScene( *_gizmo );
                }
                ImGui::GetIO().AddMouseButtonEvent( 0, false );
                Input::MouseButtonEvent event = buttonEvent( Input::InputState::RELEASED );
                CHECK( _gizmo->onMouseButtonReleased( event ) );
                frame();
                frame();
                CHECK_FALSE( _gizmo->isUsing() );
            }

            /// A press that follows a release nobody delivered, so ImGui still holds the button and the gizmo still drags
            void pressAfterLostRelease()
            {
                Input::MouseButtonEvent event = buttonEvent( Input::InputState::PRESSED );
                CHECK( _gizmo->onMouseButtonPressed( event ) );
                frame();
            }

            void undo()
            {
                CHECK( _editor.Undo() );
                resolve();
                frame();
            }

        private:
            [[nodiscard]] static Input::MouseButtonEvent buttonEvent( const Input::InputState state )
            {
                Input::MouseButtonEvent event{ nullptr, 0u };
                event.button( Input::MouseButton::MB_Left );
                event.pressedState( state );
                return event;
            }

            [[nodiscard]] F32 projectedCentre()
            {
                BoundingBox bounds{};
                bounds.reset();
                for ( const TransformOnlyNode* node : _nodes )
                {
                    bounds.add( node->transform().getWorldPosition() );
                }
                const float4 clip = _camera.viewProjectionMatrix() * float4{ bounds.getCenter(), 1.f };
                _centreY = VIEW_CENTRE * (1.f - clip.y / clip.w);
                return VIEW_CENTRE * (1.f + clip.x / clip.w);
            }

            void moveTo( const F32 x )
            {
                moveTo( x, _centreY );
            }

            void moveTo( const F32 x, const F32 y )
            {
                _mouse = ImVec2( x, y );
                ImGui::GetIO().AddMousePosEvent( x, y );
                frame();
            }

            void resolve() const
            {
                for ( const TransformOnlyNode* node : _nodes )
                {
                    TransformComponentTestAccess::ResolvePendingValues( node->transform() );
                }
            }

            Editor&                          _editor;
            ImGuiContext*                    _previousContext{ nullptr };
            ImGuiContext*                    _context{ nullptr };
            Camera                           _camera;
            Gizmo_uptr                       _gizmo;
            vector<const TransformOnlyNode*> _nodes;
            ImVec2                           _mouse{ 0.f, 0.f };
            F32                              _centreY{ VIEW_CENTRE };
            F32                              _handleSearchOffset{ 0.f };
        };
    }

    TEST_CASE( "Undoing a gizmo drag restores the transform from just before that drag", "[editor][gizmo]" )
    {
        if constexpr ( !Config::Build::ENABLE_EDITOR )
        {
            SKIP( "Requires an editor build" );
        }
        platformInitRunListener::PlatformInit();
        const platformInitRunListener::LocalizationScope localization{};
        Application app;
        Kernel kernel{ EngineCommandLine{}, app };
        PlatformContext& context = kernel.platformContext();
        SCOPE_EXIT
        {
            Attorney::KernelTestAccess::ReleaseUninitializedManagers( kernel );
            context.terminate();
        };
        Editor& editor = context.editor();

        // Destroyed components notify their context's editor, and this one has no windows to receive that
        PlatformContext nodeContext{ app };
        const TransformOnlyNode first{ nodeContext };
        const TransformOnlyNode second{ nodeContext };
        const TransformOnlyNode third{ nodeContext };
        second.transform().setPosition( 2.f, 0.f, 0.f );
        third.transform().setPosition( 0.f, 2.f, 0.f );

        GizmoSession session{ editor };
        session.setSceneNodes( { &first, &second, &third } );

        SECTION( "Every operation, for one node and for several" )
        {
            const ImGuizmo::OPERATION operation = GENERATE( ImGuizmo::TRANSLATE, ImGuizmo::ROTATE_Z, ImGuizmo::SCALE );
            const size_t nodeCount = GENERATE( size_t{ 1u }, size_t{ 2u } );
            CAPTURE( to_U32( operation ), nodeCount );

            const std::array<const TransformOnlyNode*, 2> nodes{ &first, &second };
            session.setOperation( operation );
            session.select( std::span{ nodes }.first( nodeCount ) );

            // One entry per moment between drags, all without selecting again
            std::array<std::array<TransformValues, 2>, 3> history{};
            const auto snapshot = [&]( const size_t step )
            {
                for ( size_t i = 0u; i < nodeCount; ++i )
                {
                    history[step][i] = nodes[i]->transform().getLocalValues();
                }
            };

            snapshot( 0u );
            for ( size_t step = 1u; step < history.size(); ++step )
            {
                session.press();
                session.dragBy( 60.f, 40.f );
                session.release();
                snapshot( step );
                REQUIRE( Differs( history[step][0], history[step - 1u][0] ) );
                REQUIRE( editor.UndoStackSize() == step );
            }
            CHECK( editor.unsavedSceneChanges() );

            for ( size_t step = history.size() - 1u; step-- > 0u; )
            {
                session.undo();
                for ( size_t i = 0u; i < nodeCount; ++i )
                {
                    CAPTURE( step, i );
                    CheckNear( nodes[i]->transform().getLocalValues(), history[step][i] );
                }
            }
            CHECK( editor.UndoStackSize() == 0u );
        }

        SECTION( "The saved scene state keeps a drag and its undo" )
        {
            const size_t nodeCount = GENERATE( size_t{ 1u }, size_t{ 2u } );
            CAPTURE( nodeCount );
            const std::array<const TransformOnlyNode*, 2> nodes{ &first, &second };
            session.select( std::span{ nodes }.first( nodeCount ) );

            std::array<TransformValues, 2> moved{};
            session.press();
            session.dragBy( 60.f, 0.f );
            session.release();
            for ( size_t i = 0u; i < nodeCount; ++i )
            {
                moved[i] = nodes[i]->transform().getLocalValues();
                CheckNear( Reopened( nodeContext, *nodes[i] ), moved[i] );
            }

            session.press();
            session.dragBy( 60.f, 0.f );
            session.release();
            for ( size_t i = 0u; i < nodeCount; ++i )
            {
                REQUIRE( Differs( nodes[i]->transform().getLocalValues(), moved[i] ) );
                SaveScene( *nodes[i] );
            }

            session.undo();
            for ( size_t i = 0u; i < nodeCount; ++i )
            {
                CheckNear( Reopened( nodeContext, *nodes[i] ), moved[i] );
            }
        }

        SECTION( "Keyboard focus moving from a panel to the scene on release keeps the entry" )
        {
            const std::array<const TransformOnlyNode*, 1> nodes{ &first };
            session.select( nodes );
            const TransformValues before = first.transform().getLocalValues();

            session.press();
            session.dragBy( 0.f, -80.f );
            session.release( true );
            REQUIRE( Differs( first.transform().getLocalValues(), before ) );

            REQUIRE( editor.UndoStackSize() == 1u );
            session.undo();
            CheckNear( first.transform().getLocalValues(), before );
        }

        SECTION( "Keys pressed during a drag neither split nor drop its entry" )
        {
            const std::array<const TransformOnlyNode*, 1> nodes{ &first };
            session.select( nodes );
            const TransformValues before = first.transform().getLocalValues();

            session.press();
            session.dragBy( 60.f, 0.f );
            Input::KeyEvent key{ nullptr, 0u };
            key._key = Input::KeyCode::KC_LSHIFT;
            const KeyRouting routing;
            session.gizmo().onKeyDown( key, routing );
            session.dragBy( 60.f, 0.f );
            session.gizmo().onKeyUp( key, routing );
            session.dragBy( 60.f, 0.f );
            session.release();

            REQUIRE( editor.UndoStackSize() == 1u );
            session.undo();
            CheckNear( first.transform().getLocalValues(), before );
        }

        SECTION( "A key released while the gizmo is off is no longer held" )
        {
            const std::array<const TransformOnlyNode*, 1> nodes{ &first };
            session.select( nodes );
            Input::KeyEvent key{ nullptr, 0u };
            key._key = Input::KeyCode::KC_LSHIFT;
            const KeyRouting routing;
            session.gizmo().onKeyDown( key, routing );
            session.frame();
            REQUIRE( ImGui::GetIO().KeyShift );

            session.gizmo().enable( false );
            session.gizmo().onKeyUp( key, routing );
            session.gizmo().enable( true );
            session.frame();
            CHECK_FALSE( ImGui::GetIO().KeyShift );
        }

        SECTION( "A press after a lost release starts a new entry" )
        {
            const std::array<const TransformOnlyNode*, 1> nodes{ &first };
            session.select( nodes );
            const TransformValues before = first.transform().getLocalValues();

            session.press();
            session.dragBy( 60.f, 0.f );
            const TransformValues interrupted = first.transform().getLocalValues();

            session.pressAfterLostRelease();
            session.dragBy( 60.f, 0.f );
            session.release();
            REQUIRE( Differs( first.transform().getLocalValues(), interrupted ) );

            REQUIRE( editor.UndoStackSize() == 2u );
            session.undo();
            CheckNear( first.transform().getLocalValues(), interrupted );
            session.undo();
            CheckNear( first.transform().getLocalValues(), before );
        }

        SECTION( "Undo leaves nodes from an earlier, larger selection alone" )
        {
            const std::array<const TransformOnlyNode*, 3> nodes{ &first, &second, &third };
            session.select( nodes );
            session.press();
            session.dragBy( 60.f, 0.f );
            session.release();

            session.select( std::span{ nodes }.first( 2u ) );
            session.press();
            session.dragBy( 60.f, 0.f );
            session.release();

            third.transform().setPosition( -5.f, -5.f, 0.f );
            TransformComponentTestAccess::ResolvePendingValues( third.transform() );
            const TransformValues moved = third.transform().getLocalValues();
            session.undo();
            CheckNear( TransformComponentTestAccess::PendingLocalValues( third.transform() ), moved );
        }

        SECTION( "A drag in equal snapped steps ends where a single jump of the mouse does" )
        {
            const ImGuizmo::OPERATION operation = GENERATE( ImGuizmo::TRANSLATE, ImGuizmo::ROTATE_Z, ImGuizmo::SCALE );
            const size_t nodeCount = GENERATE( size_t{ 1u }, size_t{ 2u } );
            CAPTURE( to_U32( operation ), nodeCount );

            const std::array<const TransformOnlyNode*, 2> nodes{ &first, &second };
            session.setOperation( operation );
            GizmoTestAccess::EnableSnap( session.gizmo() );
            session.select( std::span{ nodes }.first( nodeCount ) );

            constexpr U32 UNITS = 4u;
            constexpr F32 PIXELS_PER_UNIT = 43.3f;
            const auto dragInSteps = [&]( const U32 steps )
            {
                session.press();
                session.dragBy( PIXELS_PER_UNIT * UNITS, PIXELS_PER_UNIT * UNITS, steps );
                session.release();
                REQUIRE( editor.UndoStackSize() == 1u );
                const std::array result{ first.transform().getLocalValues(), second.transform().getLocalValues() };
                session.undo();
                return result;
            };

            const auto jump = dragInSteps( 1u );
            const auto steady = dragInSteps( UNITS );
            for ( size_t i = 0u; i < nodeCount; ++i )
            {
                CAPTURE( i );
                REQUIRE( Differs( jump[i], nodes[i]->transform().getLocalValues() ) );
                CheckNear( steady[i], jump[i] );
            }
        }

        SECTION( "The gizmo sits in the middle of the selected nodes" )
        {
            first.transform().setPosition( 3.f, 4.f, -1.f );
            second.transform().setPosition( 5.f, 2.f, -3.f );
            const std::array<const TransformOnlyNode*, 2> nodes{ &first, &second };
            session.select( nodes );
            CHECK( GizmoTestAccess::Centre( session.gizmo() ).compare( float3{ 4.f, 3.f, -2.f }, 0.0001f ) );
        }
    }
}
