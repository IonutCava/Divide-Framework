// Copyright (c) 2026 DIVIDE-Studio

#include "UnitTests/unitTestCommon.h"

#include "Core/Headers/Application.h"
#include "Core/Headers/PlatformContext.h"
#include "Rendering/Camera/Headers/Camera.h"
#include "TransformTestHelpers.h"

namespace Divide
{
    namespace
    {
        using Attorney::TransformComponentTestAccess;
        using UnitTests::TransformOnlyNode;

        constexpr F32 RADIUS    = 4.f;
        constexpr F32 TOLERANCE = 0.001f;
        constexpr U64 FRAME_US  = 16'667u;

        struct FollowedNode
        {
            explicit FollowedNode( const Camera::Mode mode )
                : _camera( Camera::CreateCamera( "camera_target_test", mode ) )
            {
                place( { 5.f, 2.f, -7.f }, 70.f );
                _camera->setGlobalAxis( true, false, false );
                _camera->minRadius( 1.f );
                _camera->maxRadius( 10.f );
                _camera->curRadius( RADIUS );
                _camera->setTarget( &_node.transform() );
                runFrame();
            }

            ~FollowedNode()
            {
                DIVIDE_EXPECTED_CALL( Camera::DestroyCamera( _camera ) );
            }

            void place( const float3& position, const F32 yawDegrees )
            {
                _node.transform().setPosition( position );
                _node.transform().setRotation( Angle::DEGREES_F{ 0.f }, Angle::DEGREES_F{ yawDegrees }, Angle::DEGREES_F{ 0.f } );
                TransformComponentTestAccess::ResolvePendingValues( _node.transform() );
            }

            void runFrame( const F32 yawDegrees = 0.f )
            {
                Camera::Update( FRAME_US );
                if ( yawDegrees != 0.f )
                {
                    _camera->rotateYaw( Angle::DEGREES_F{ yawDegrees / ( _camera->speedFactor().turn * Time::MicrosecondsToSeconds<F32>( FRAME_US ) ) } );
                }
                auto updated = _camera->updateLookAt();
                DIVIDE_UNUSED( updated );
            }

            [[nodiscard]] float3 forward() const
            {
                return _camera->viewMatrix().getForwardDirection();
            }

            void checkLooksAtNode() const
            {
                const float3 toNode = _node.transform().getWorldPosition() - _camera->snapshot()._eye;
                CHECK( toNode.compare( forward() * RADIUS, TOLERANCE ) );
            }

            platformInitRunListener::LocalizationScope _localization;
            Application                                _app;
            PlatformContext                            _context{ _app };
            TransformOnlyNode                          _node{ _context };
            Camera*                                    _camera{ nullptr };
        };
    }

    TEST_CASE( "A camera with a target looks at it from its distance", "[camera]" )
    {
        platformInitRunListener::PlatformInit();
        const Camera::Mode mode = GENERATE( Camera::Mode::ORBIT, Camera::Mode::THIRD_PERSON );
        CAPTURE( mode );
        FollowedNode view{ mode };
        view.checkLooksAtNode();

        view.place( { -20.f, 0.f, 3.f }, -30.f );
        view.runFrame();
        view.checkLooksAtNode();
    }

    TEST_CASE( "A camera looks at a new target in the same frame", "[camera]" )
    {
        platformInitRunListener::PlatformInit();
        FollowedNode view{ Camera::Mode::ORBIT };
        TransformOnlyNode other{ view._context };
        other.transform().setPosition( float3{ 30.f, 1.f, 12.f } );
        TransformComponentTestAccess::ResolvePendingValues( other.transform() );

        view._camera->setTarget( &other.transform() );
        CHECK( view._camera->updateLookAt() );
        const float3 toOther = other.transform().getWorldPosition() - view._camera->snapshot()._eye;
        CHECK( toOther.compare( view.forward() * RADIUS, TOLERANCE ) );

        view._camera->setTarget( nullptr );
    }

    TEST_CASE( "An orbit camera stays where the user turned it", "[camera]" )
    {
        platformInitRunListener::PlatformInit();
        FollowedNode view{ Camera::Mode::ORBIT };
        const float3 before = view.forward();

        view.runFrame( 90.f );
        const float3 turned = view.forward();
        CHECK( Dot( before, turned ) == Catch::Approx( 0.f ).margin( TOLERANCE ) );
        view.checkLooksAtNode();

        view.runFrame();
        CHECK( view.forward().compare( turned, TOLERANCE ) );
        view.checkLooksAtNode();
    }

    TEST_CASE( "A third person camera looks where its target looks", "[camera]" )
    {
        platformInitRunListener::PlatformInit();
        FollowedNode view{ Camera::Mode::THIRD_PERSON };
        CHECK( view.forward().compare( view._node.transform().getFwdVector(), TOLERANCE ) );
    }
} // namespace Divide
