// Copyright (c) 2026 DIVIDE-Studio

#include "Headers/Camera.h"
#include "Utility/Headers/XMLNode.h"

#include "Utility/Headers/Localization.h"
#include "Scenes/Headers/SceneState.h"
#include "Graphs/Headers/SceneGraphNode.h"
#include "ECS/Components//Headers/TransformComponent.h"

namespace Divide
{

    namespace TypeUtil
    {
        const char* FStopsToString( const FStops stop ) noexcept
        {
            return Names::fStops[to_base( stop )];
        }

        FStops StringToFStops( const string& name )
        {
            for ( U8 i = 0; i < to_U8( FStops::COUNT ); ++i )
            {
                if ( strcmp( name.c_str(), Names::fStops[i] ) == 0 )
                {
                    return static_cast<FStops>(i);
                }
            }

            return FStops::COUNT;
        }

        F32 StringToAperture( const string& name )
        {
            const FStops stop = StringToFStops( name );
            return g_FStopValues[to_base( stop == FStops::COUNT ? FStops::F_1_4 : stop )];
        }

        const char* CameraModeToString( const Camera::Mode mode ) noexcept
        {
            return Names::cameraMode[to_base( mode )];
        }

        Camera::Mode StringToCameraMode( const string& name )
        {

            for ( U8 i = 0; i < to_U8( Camera::Mode::COUNT ); ++i )
            {
                if ( strcmp( name.c_str(), Names::cameraMode[i] ) == 0 )
                {
                    return static_cast<Camera::Mode>(i);
                }
            }

            return Camera::Mode::COUNT;
        }
    }

    struct CameraEntry
    {
        CameraEntry() = default;
        CameraEntry( Camera_uptr&& camera, const size_t useCount ) noexcept
            : _camera( MOV(camera) )
            , _useCount( useCount )
        {
        }

        Camera_uptr _camera;
        std::atomic_size_t _useCount{0u};
    };

    namespace
    {
        const float4 FULL_PROJECTION_CROP{ -1.f, -1.f, 1.f, 1.f };

        /// The rectangle (left, right, bottom, top) that an orthographic snapshot's uncropped view covers
        [[nodiscard]] float4 OrthoRectOf( const CameraSnapshot& snapshot ) noexcept
        {
            const float4& crop     = snapshot._projectionCrop;
            const float2  halfSize = (crop.zw - crop.xy) * 0.5f;
            const float2  centre   = (crop.zw + crop.xy) * 0.5f;

            // The uncropped view's edges in the snapshot's normalised device coordinates. An orthographic projection maps a
            // view-space x to x * m[0][0] + m[3][0], and y likewise.
            const float2 ndcMin{ (-1.f - centre.x) / halfSize.x, (-1.f - centre.y) / halfSize.y };
            const float2 ndcMax{ ( 1.f - centre.x) / halfSize.x, ( 1.f - centre.y) / halfSize.y };

            const mat4<F32>& projection = snapshot._projectionMatrix;
            return float4{ (ndcMin.x - projection.m[3][0]) / projection.m[0][0],
                           (ndcMax.x - projection.m[3][0]) / projection.m[0][0],
                           (ndcMin.y - projection.m[3][1]) / projection.m[1][1],
                           (ndcMax.y - projection.m[3][1]) / projection.m[1][1] };
        }

        /// Leaves the rectangle alone if the matrix swaps the axes, because then no rectangle can describe it
        void UpdateOrthoRect( const CameraSnapshot& snapshot, float4& rectInOut ) noexcept
        {
            const mat4<F32>& projection = snapshot._projectionMatrix;
            if ( projection.m[0][0] != 0.f && projection.m[1][1] != 0.f )
            {
                rectInOut = OrthoRectOf( snapshot );
            }
        }

        using CameraPool = eastl::list<CameraEntry>;

        std::array<Camera*, to_base( Camera::UtilityCamera::COUNT )> _utilityCameras;
        std::array<std::array<Camera*, to_base( RenderStage::COUNT )>, 2u> s_stageUtilityCameras{};
        U32 s_changeCameraId = 0u;
        CameraListenerMap s_changeCameraListeners;
        CameraPool s_cameraPool;
        SharedMutex s_cameraPoolLock;

        /// Turn, tilt and lean of a view, in that order: positive pitch looks down and pitch stays in [-90, 90]
        [[nodiscard]] vec3<Angle::DEGREES_F> ViewAngles( const float3& forward, const float3& right ) noexcept
        {
            constexpr F32 VERTICAL = 1.f - 1e-6f;

            // Looking straight up or down leaves no heading, so all of the turn counts as yaw
            const float3 levelRight = std::abs( forward.y ) < VERTICAL ? Normalized( Cross( forward, WORLD_Y_AXIS ) )
                                                                       : Normalized( float3{ right.x, 0.f, right.z } );
            const float3 levelUp = Cross( levelRight, forward );

            vec3<Angle::RADIANS_F> angles{};
            angles.pitch = -std::asin( CLAMPED( forward.y, -1.f, 1.f ) );
            angles.yaw = std::atan2( levelRight.z, levelRight.x );
            angles.roll = std::atan2( -Dot( right, levelUp ), Dot( right, levelRight ) );
            return Angle::to_DEGREES( angles );
        }

        float3 ExtractCameraPos2( const mat4<F32>& a_modelView ) noexcept
        {
            PROFILE_SCOPE_AUTO( Profiler::Category::GameLogic );

            // Get the 3 basis vector planes at the camera origin and transform them into model space.
            //  
            // NOTE: Planes have to be transformed by the inverse transpose of a matrix
            //       Nice reference here: http://www.opengl.org/discussion_boards/showthread.php/159564-Clever-way-to-transform-plane-by-matrix
            //
            //       So for a transform to model space we need to do:
            //            inverse(transpose(inverse(MV)))
            //       This equals : transpose(MV) - see Lemma 5 in http://mathrefresher.blogspot.com.au/2007/06/transpose-of-matrix.html
            //
            // As each plane is simply (1,0,0,0), (0,1,0,0), (0,0,1,0) we can pull the data directly from the transpose matrix.
            //  
            const mat4<F32> modelViewT( a_modelView.getTranspose() );

            // Get plane normals 
            const float4& n1( modelViewT.getRow( 0 ) );
            const float4& n2( modelViewT.getRow( 1 ) );
            const float4& n3( modelViewT.getRow( 2 ) );

            // Get plane distances
            const F32 d1( n1.w );
            const F32 d2( n2.w );
            const F32 d3( n3.w );

            // Get the intersection of these 3 planes 
            // (using math from RealTime Collision Detection by Christer Ericson)
            const float3 n2n3 = Cross( n2.xyz, n3.xyz );
            const F32 denom = Dot( n1.xyz, n2n3 );
            const float3 top = n2n3 * d1 + Cross( n1.xyz, d3 * n2.xyz - d2 * n3.xyz );
            return top / -denom;
        }
    }

    void Camera::Update( const U64 deltaTimeUS )
    {
        PROFILE_SCOPE_AUTO( Profiler::Category::GameLogic );

        s_lastFrameTimeSec = Time::MicrosecondsToSeconds<F32>( deltaTimeUS );

        SharedLock<SharedMutex> r_lock( s_cameraPoolLock );
        for ( CameraEntry& cameEntry : s_cameraPool )
        {
            cameEntry._camera->update();
        }
    }

    Camera* Camera::GetUtilityCamera( const UtilityCamera type )
    {
        if ( type != UtilityCamera::COUNT )
        {
            return _utilityCameras[to_base( type )];
        }

        return nullptr;
    }

    Camera* Camera::GetUtilityCamera( const UtilityCamera type, const RenderStage stage )
    {
        if ( stage == RenderStage::COUNT || (type != UtilityCamera::CUBE && type != UtilityCamera::DUAL_PARABOLOID) )
        {
            DIVIDE_UNEXPECTED_CALL_MSG( "A stage utility camera requires a valid stage and a cube or paraboloid camera" );
        }
        return s_stageUtilityCameras[type == UtilityCamera::CUBE ? 0u : 1u][to_base( stage )];
    }

    void Camera::InitPool()
    {
        _utilityCameras[to_base( UtilityCamera::DEFAULT )] = CreateCamera( "DefaultCamera", Mode::FREE_FLY );
        _utilityCameras[to_base( UtilityCamera::_2D )] = CreateCamera( "2DRenderCamera", Mode::STATIC );
        _utilityCameras[to_base( UtilityCamera::_2D_FLIP_Y )] = CreateCamera( "2DRenderCameraFlipY", Mode::STATIC );
        _utilityCameras[to_base( UtilityCamera::CUBE )] = CreateCamera( "CubeCamera", Mode::STATIC );
        _utilityCameras[to_base( UtilityCamera::DUAL_PARABOLOID )] = CreateCamera( "DualParaboloidCamera", Mode::STATIC );
        for ( size_t stage = 0u; stage < to_base( RenderStage::COUNT ); ++stage )
        {
            s_stageUtilityCameras[0][stage] = CreateCamera( Util::StringFormat( "CubeCamera_Stage_{}", stage ), Mode::STATIC );
            s_stageUtilityCameras[1][stage] = CreateCamera( Util::StringFormat( "DualParaboloidCamera_Stage_{}", stage ), Mode::STATIC );
        }
    }

    void Camera::DestroyPool()
    {
        Console::printfn( LOCALE_STR( "CAMERA_MANAGER_DELETE" ) );
        _utilityCameras.fill( nullptr );
        for ( auto& cameras : s_stageUtilityCameras )
        {
            cameras.fill( nullptr );
        }
        LockGuard<SharedMutex> w_lock( s_cameraPoolLock );
        s_cameraPool.clear();
    }

    Camera* Camera::CreateCamera( const Str<256>& cameraName, const Camera::Mode mode )
    {
        const U64 targetHash = _ID( cameraName.c_str() );

        CameraEntry* camera = FindCameraEntry( targetHash );
        if ( camera != nullptr )
        {
            camera->_useCount.fetch_add( 1u );
            return camera->_camera.get();
        }

        // Cache miss
        LockGuard<SharedMutex> w_lock( s_cameraPoolLock );
        // Search again in case another thread created it in the meantime
        camera = FindCameraEntryLocked( targetHash );
        if ( camera != nullptr )
        {
            camera->_useCount.fetch_add( 1u );
            return camera->_camera.get();
        }

        s_cameraPool.emplace_back( std::make_unique<Camera>(cameraName, mode), 1u);

        return s_cameraPool.back()._camera.get();
    }

    bool Camera::DestroyCamera( Camera*& camera )
    {
        if ( camera == nullptr )
        {
            return true;
        }

        const U64 targetHash = _ID( camera->resourceName().c_str() );
        camera = nullptr;

        LockGuard<SharedMutex> w_lock( s_cameraPoolLock );

        return erase_if( s_cameraPool,
                         [targetHash]( CameraEntry& camEntry )
                         {
                            if (_ID( camEntry._camera->resourceName().c_str() ) == targetHash)
                            {
                                camEntry._useCount.fetch_sub( 1u );
                                return camEntry._useCount == 0u;
                            }

                            return false;
                         }) > 0;
    }

    CameraEntry* Camera::FindCameraEntry( const U64 nameHash )
    {
        PROFILE_SCOPE_AUTO( Profiler::Category::GameLogic );

        SharedLock<SharedMutex> r_lock( s_cameraPoolLock );
        return FindCameraEntryLocked( nameHash );
    }

    CameraEntry* Camera::FindCameraEntryLocked( const U64 nameHash )
    {
        auto it = eastl::find_if( begin( s_cameraPool ),
                                  end( s_cameraPool ),
                                  [nameHash]( CameraEntry& camEntry )
                                  {
                                      return _ID( camEntry._camera->resourceName().c_str() ) == nameHash;
                                  } );
        if ( it != std::end( s_cameraPool ) )
        {
            return &(*it);
        }

        return nullptr;
    }

    Camera* Camera::FindCamera( U64 nameHash )
    {
        CameraEntry* entry = FindCameraEntry( nameHash );
        if ( entry != nullptr )
        {
            return entry->_camera.get();
        }

        return nullptr;
    }

    void Camera::ForEachCamera( const CameraVisitor& visitor )
    {
        PROFILE_SCOPE_AUTO( Profiler::Category::GameLogic );

        SharedLock<SharedMutex> r_lock( s_cameraPoolLock );
        for ( CameraEntry& entry : s_cameraPool )
        {
            visitor( *entry._camera );
        }
    }

    void Camera::ReleaseTarget( const TransformComponent* target )
    {
        if ( target == nullptr )
        {
            return;
        }

        ForEachCamera( [target]( Camera& camera )
        {
            if ( camera._targetTransform == target )
            {
                camera.setTarget( nullptr );
            }
        } );
    }

    bool Camera::RemoveChangeListener( const U32 id )
    {
        PROFILE_SCOPE_AUTO( Profiler::Category::GameLogic );

        const auto it = s_changeCameraListeners.find( id );
        if ( it != std::cend( s_changeCameraListeners ) )
        {
            s_changeCameraListeners.erase( it );
            return true;
        }

        return false;
    }

    U32 Camera::AddChangeListener( const CameraListener& f )
    {
        PROFILE_SCOPE_AUTO( Profiler::Category::GameLogic );

        s_changeCameraListeners.emplace( ++s_changeCameraId, f );
        return s_changeCameraId;
    }

    Camera::Camera( const std::string_view name, const Mode mode, const float3& eye )
        : Resource( name, "Camera" )
        , _mode( mode )
    {
        _data._fov = 60.0f;
        _data._aspectRatio = 1.77f;
        _data._viewMatrix.identity();
        _data._invViewMatrix.identity();
        _data._projectionMatrix.identity();
        _data._invProjectionMatrix.identity();
        _data._zPlanes.set( 0.1f, 1000.0f );
        _data._orientation.identity();

        setEye( eye );

        if (mode == Mode::THIRD_PERSON || mode == Mode::ORBIT)
        {

            _rollLimits._enabled = true;
            _rollLimits._limits.min = -89.f;
            _rollLimits._limits.max =  89.f;

            _pitchLimits._enabled = true;
            _pitchLimits._limits.min = -75.f;
            _pitchLimits._limits.max =  75.f;
        }
    }

    void Camera::fromCamera( const Camera& camera )
    {
        PROFILE_SCOPE_AUTO( Profiler::Category::GameLogic );

        _reflectionPlane = camera._reflectionPlane;
        _reflectionActive = camera._reflectionActive;
        _rotationAccumulator = camera._rotationAccumulator;
        _translationAccumulator = camera._translationAccumulator;
        _pitchLimits = camera._pitchLimits;
        _yawLimits = camera._yawLimits;
        _rollLimits = camera._rollLimits;
        _maxRadius = camera._maxRadius;
        _minRadius = camera._minRadius;
        _curRadius = camera._curRadius;
        _offsetDir.set( camera._offsetDir );
        _cameraRotation.set( camera._cameraRotation );
        _targetTransform = camera._targetTransform;
        _speedFactor = camera._speedFactor;
        _orthoRect.set( camera._orthoRect );
        setGlobalAxis(camera._yawFixed, camera._pitchFixed, camera._rollFixed );
        rotationLocked( camera._rotationLocked );
        movementLocked( camera._movementLocked );
        frustumLocked( camera._frustumLocked );
        applySnapshot( camera.snapshot(), &camera._orthoRect );
    }

    void Camera::fromSnapshot( const CameraSnapshot& snapshot )
    {
        applySnapshot( snapshot, nullptr );
    }

    void Camera::applySnapshot( const CameraSnapshot& snapshot, const float4* orthoRect )
    {
        PROFILE_SCOPE_AUTO( Profiler::Category::GameLogic );

        setEye( snapshot._eye );
        setRotation( snapshot._orientation );
        setAspectRatio( snapshot._aspectRatio );
        setVerticalFoV( snapshot._fov );
        if ( snapshot._hasCustomProjection )
        {
            // Nothing here can rebuild this matrix, and it already includes the snapshot's crop
            setProjection( snapshot._projectionMatrix, snapshot._zPlanes, snapshot._isOrthoCamera );
            _data._projectionCrop = snapshot._projectionCrop;
            if ( orthoRect != nullptr )
            {
                _orthoRect = *orthoRect;
            }
            else if ( snapshot._isOrthoCamera )
            {
                UpdateOrthoRect( snapshot, _orthoRect );
            }
        }
        else
        {
            if ( snapshot._isOrthoCamera )
            {
                setProjection( orthoRect != nullptr ? *orthoRect : OrthoRectOf( snapshot ), snapshot._zPlanes );
            }
            else
            {
                setProjection( snapshot._aspectRatio, snapshot._fov, snapshot._zPlanes );
            }
            setProjectionCrop( snapshot._projectionCrop.xy, snapshot._projectionCrop.zw );
        }
        updateLookAt();
    }

    void Camera::update() noexcept
    {
        if ( !followsTarget() )
        {
            return;
        }

        PROFILE_SCOPE_AUTO( Profiler::Category::GameLogic );

        if ( mode() == Mode::THIRD_PERSON )
        {
            setOrientation( _targetTransform->getWorldOrientation().inverse() );
        }
        _viewMatrixDirty = true;
    }

    bool Camera::followsTarget() const noexcept
    {
        return ( mode() == Mode::ORBIT || mode() == Mode::THIRD_PERSON ) && _targetTransform != nullptr;
    }

    void Camera::setTarget( TransformComponent* tComp, const float3& offsetDirection ) noexcept
    {
        _targetTransform = tComp;
        _offsetDir = Normalized( offsetDirection );
        _viewMatrixDirty = true;
    }

    const mat4<F32>& Camera::lookAt( const mat4<F32>& viewMatrix )
    {
        PROFILE_SCOPE_AUTO( Profiler::Category::GameLogic );

        _data._eye.set( ExtractCameraPos2( viewMatrix ) );
        _data._orientation.fromMatrix( viewMatrix );
        _data._orientation.normalize();
        _data._orientation = _data._orientation.inverse();

        _rotationAccumulator.reset();
        _translationAccumulator.reset();

        _viewMatrixDirty = true;
        _frustumDirty = true;

        updateViewMatrix();

        return _data._viewMatrix;
    }

    const mat4<F32>& Camera::lookAt( const float3& eye,
                                     const float3& target,
                                     const float3& up )
    {
        PROFILE_SCOPE_AUTO( Profiler::Category::GameLogic );

        return lookAt( LookAt( eye, target, up ) );
    }

    bool Camera::updateLookAt()
    {
        PROFILE_SCOPE_AUTO( Profiler::Category::GameLogic );

        bool cameraUpdated = false;

        cameraUpdated = updateViewMatrix() || cameraUpdated;
        cameraUpdated = updateProjection() || cameraUpdated;
        cameraUpdated = updateFrustum()    || cameraUpdated;

        if ( cameraUpdated )
        {
            mat4<F32>::Multiply( _data._projectionMatrix, _data._viewMatrix, _viewProjectionMatrix );

            for ( const auto& it : _updateCameraListeners )
            {
                it.second( *this );
            }
        }

        return cameraUpdated;
    }

    void Camera::rotate( const quatf& q )
    {
        const vec3<Angle::DEGREES_F> euler = Angle::to_DEGREES(q.getEuler());
        rotate(euler.yaw, euler.pitch, euler.roll);
    }

    bool Camera::removeUpdateListener( const U32 id )
    {
        PROFILE_SCOPE_AUTO( Profiler::Category::GameLogic );

        const auto& it = _updateCameraListeners.find( id );
        if ( it != std::cend( _updateCameraListeners ) )
        {
            _updateCameraListeners.erase( it );
            return true;
        }

        return false;
    }

    U32 Camera::addUpdateListener( const CameraListener& f )
    {
        PROFILE_SCOPE_AUTO( Profiler::Category::GameLogic );

        _updateCameraListeners.emplace( ++_updateCameraId, f );
        return _updateCameraId;
    }

    void Camera::setReflection( const Plane<F32>& reflectionPlane ) noexcept
    {
        _reflectionPlane = reflectionPlane;
        _reflectionActive = true;
        _viewMatrixDirty = true;
    }

    void Camera::clearReflection() noexcept
    {
        _reflectionActive = false;
        _viewMatrixDirty = true;
    }

    bool Camera::updateProjection() noexcept
    {
        PROFILE_SCOPE_AUTO( Profiler::Category::GameLogic );

        if ( _projectionDirty )
        {
            if ( _data._isOrthoCamera )
            {
                _data._projectionMatrix = Ortho( _orthoRect.left,
                                                 _orthoRect.right,
                                                 _orthoRect.bottom,
                                                 _orthoRect.top,
                                                 _data._zPlanes.x,
                                                 _data._zPlanes.y );
            }
            else
            {
                _data._projectionMatrix = Perspective( _data._fov,
                                                       _data._aspectRatio,
                                                       _data._zPlanes.x,
                                                       _data._zPlanes.y );
            }
            if ( _data._projectionCrop != FULL_PROJECTION_CROP )
            {
                _data._projectionMatrix = mat4<F32>::Multiply( ProjectionCropMatrix( _data._projectionCrop ), _data._projectionMatrix );
            }
            _data._projectionMatrix.getInverse( _data._invProjectionMatrix );
            _frustumDirty = true;
            _projectionDirty = false;
            return true;
        }

        return false;
    }

    const mat4<F32>& Camera::setProjection( const float2 zPlanes )
    {
        return setProjection( _data._fov, zPlanes );
    }

    const mat4<F32>& Camera::setProjection( const Angle::DEGREES_F verticalFoV, const float2 zPlanes )
    {
        return setProjection( _data._aspectRatio, verticalFoV, zPlanes );
    }

    const mat4<F32>& Camera::setProjection( const F32 aspectRatio, const Angle::DEGREES_F verticalFoV, const float2 zPlanes )
    {
        PROFILE_SCOPE_AUTO( Profiler::Category::GameLogic );

        setAspectRatio( aspectRatio );
        setVerticalFoV( verticalFoV );

        _data._zPlanes        = zPlanes;
        _data._isOrthoCamera  = false;
        _data._projectionCrop = FULL_PROJECTION_CROP;
        requestProjectionRebuild();
        updateProjection();

        return projectionMatrix();
    }

    const mat4<F32>& Camera::setProjection( const float4& rect, const float2 zPlanes )
    {
        PROFILE_SCOPE_AUTO( Profiler::Category::GameLogic );

        _data._zPlanes        = zPlanes;
        _orthoRect            = rect;
        _data._isOrthoCamera  = true;
        _data._projectionCrop = FULL_PROJECTION_CROP;
        requestProjectionRebuild();
        updateProjection();

        return projectionMatrix();
    }

    const mat4<F32>& Camera::setProjection( const mat4<F32>& projection, const float2 zPlanes, const bool isOrtho ) noexcept
    {
        PROFILE_SCOPE_AUTO( Profiler::Category::GameLogic );

        _data._projectionMatrix.set( projection );
        _data._projectionMatrix.getInverse( _data._invProjectionMatrix );
        _data._projectionCrop      = FULL_PROJECTION_CROP;
        _data._zPlanes             = zPlanes;
        _data._isOrthoCamera       = isOrtho;
        _data._hasCustomProjection = true;
        _projectionDirty           = false;
        _frustumDirty              = true;
        if ( isOrtho )
        {
            UpdateOrthoRect( _data, _orthoRect );
        }

        return _data._projectionMatrix;
    }

    void Camera::setProjectionCrop( const float2& ndcMin, const float2& ndcMax ) noexcept
    {
        updateProjection(); // The crop below replaces the one in the matrix, so that must be current

        const float4 crop{ ndcMin.x, ndcMin.y, ndcMax.x, ndcMax.y };
        if ( crop == _data._projectionCrop )
        {
            return;
        }

        CameraSnapshot uncropped{};
        uncropped._projectionCrop = _data._projectionCrop;
        uncropped._projectionMatrix = _data._projectionMatrix;
        uncropped._viewMatrix.identity();

        _data._projectionCrop = crop;
        _data._projectionMatrix = mat4<F32>::Multiply( ProjectionCropMatrix( crop ), FullViewProjection( uncropped ) );
        _data._projectionMatrix.getInverse( _data._invProjectionMatrix );
        _frustumDirty = true;
    }

    void Camera::setAspectRatio( const F32 ratio ) noexcept
    {
        _data._aspectRatio = ratio;
        requestProjectionRebuild();
    }

    void Camera::setVerticalFoV( const Angle::DEGREES_F verticalFoV ) noexcept
    {
        _data._fov = verticalFoV;
        requestProjectionRebuild();
    }

    void Camera::setHorizontalFoV( const Angle::DEGREES_F horizontalFoV ) noexcept
    {
        _data._fov = Angle::to_VerticalFoV( horizontalFoV, to_D64( _data._aspectRatio ) );
        requestProjectionRebuild();
    }

    void Camera::setZPlanes( const float2 zPlanes ) noexcept
    {
        _data._zPlanes = zPlanes;
        requestProjectionRebuild();
    }

    void Camera::requestProjectionRebuild() noexcept
    {
        _data._hasCustomProjection = false;
        _projectionDirty           = true;
    }

    Angle::DEGREES_F Camera::getHorizontalFoV() const noexcept
    {
        return Angle::to_HorizontalFoV( _data._fov, to_D64( _data._aspectRatio ) );
    }

    void Camera::setRotation( const Angle::DEGREES_F yaw, const Angle::DEGREES_F pitch, const Angle::DEGREES_F roll ) noexcept
    {
        _data._orientation.fromEuler(Angle::to_RADIANS(pitch), Angle::to_RADIANS(yaw), Angle::to_RADIANS(roll));
        _rotationAccumulator.reset();
        _viewMatrixDirty = true;
    }

    void Camera::rotate( Angle::DEGREES_F yaw, Angle::DEGREES_F pitch, Angle::DEGREES_F roll ) noexcept
    {
        const F32 turnSpeed = speedFactor().turn * s_lastFrameTimeSec;
        _rotationAccumulator.yaw   += yaw   * turnSpeed;
        _rotationAccumulator.pitch += pitch * turnSpeed;
        _rotationAccumulator.roll  += roll  * turnSpeed;

        _viewMatrixDirty = true;
    }

    void Camera::rotateYaw( const Angle::DEGREES_F angle )
    {
        rotate(angle, 0.f, 0.f);
    }

    void Camera::rotatePitch( const Angle::DEGREES_F angle )
    {
        rotate(0.f, angle, 0.f);
    }

    void Camera::rotateRoll( const Angle::DEGREES_F angle )
    {
        rotate(0.f, 0.f, angle);
    }

    void Camera::move( const F32 strafe, const F32 height, const F32 forward ) noexcept
    {
        if ( _movementLocked )
        {
            return;
        }

        PROFILE_SCOPE_AUTO( Profiler::Category::GameLogic );

        const F32 moveSpeed = speedFactor().move * s_lastFrameTimeSec;
        _translationAccumulator.forward += forward * moveSpeed;
        _translationAccumulator.right   += strafe  * moveSpeed;
        _translationAccumulator.up      += height  * moveSpeed;

        _viewMatrixDirty = true;
    }

    bool Camera::moveFromPlayerState( const SceneStatePerPlayer& playerState )
    {
        PROFILE_SCOPE_AUTO( Profiler::Category::GameLogic );

        float3 relMovement{};
        relMovement.forward = playerState._moveFB.topValue();
        relMovement.right   = playerState._moveLR.topValue();
        relMovement.up      = playerState._moveUD.topValue();

        const vec3<Angle::DEGREES_F> relRotation
        {
             playerState._angleUD.topValue(),
             playerState._angleLR.topValue(),
             playerState._roll.topValue()
        };
        
        bool updated = false;
        if ( mode() == Mode::FREE_FLY )
        {
            if ( relMovement.lengthSquared() > 0.f)
            {
                move(relMovement.right, relMovement.up, relMovement.forward);
                updated = true;
            };
        }

        if (relRotation.lengthSquared() > 0.f)
        {
            rotate(relRotation.yaw, relRotation.pitch, relRotation.roll);
            updated = true;
        }

        if ( mode() == Mode::ORBIT || mode() == Mode::THIRD_PERSON )
        {
            updated = zoom( playerState._zoom.topValue() ) || updated;
        }
        else if (playerState._zoom.top()._direction != MoveDirection::NONE)
        {
            move(0.f, 0.f, playerState._zoom.topValue());
            updated = true;
        }

        return updated;
    }

    bool Camera::zoom( const F32 zoomFactor ) noexcept
    {
        if ( !IS_ZERO( zoomFactor ) )
        {
            curRadius( _curRadius += zoomFactor * speedFactor().zoom * s_lastFrameTimeSec * -0.01f );
            return true;
        }

        return false;
    }


    bool Camera::updateViewMatrix() noexcept
    {
        PROFILE_SCOPE_AUTO( Profiler::Category::GameLogic );

        if ( !_viewMatrixDirty )
        {
            return false;
        }

        if (!_rotationLocked && _rotationAccumulator.lengthSquared() > 0.f)
        {
            if (_pitchLimits._enabled || _yawLimits._enabled || _rollLimits._enabled)
            {
                const vec3<Angle::DEGREES_F> angles = ViewAngles(worldForwardAxis() * _data._orientation, worldRightAxis() * _data._orientation);

                if (_pitchLimits._enabled)
                {
                    _rotationAccumulator.pitch = std::max(_pitchLimits._limits.min - angles.pitch, _rotationAccumulator.pitch);
                    _rotationAccumulator.pitch = std::min(_pitchLimits._limits.max - angles.pitch, _rotationAccumulator.pitch);
                }

                if (_yawLimits._enabled)
                {
                    _rotationAccumulator.yaw = std::max(_yawLimits._limits.min - angles.yaw, _rotationAccumulator.yaw);
                    _rotationAccumulator.yaw = std::min(_yawLimits._limits.max - angles.yaw, _rotationAccumulator.yaw);
                }

                if (_rollLimits._enabled)
                {
                    _rotationAccumulator.roll = std::max(_rollLimits._limits.min - angles.roll, _rotationAccumulator.roll);
                    _rotationAccumulator.roll = std::min(_rollLimits._limits.max - angles.roll, _rotationAccumulator.roll);
                }
            }

            const quatf yaw(   worldUpAxis(),       Angle::to_RADIANS(_rotationAccumulator.yaw));
            const quatf pitch( worldRightAxis(),    Angle::to_RADIANS(_rotationAccumulator.pitch));
            const quatf roll(  worldForwardAxis(), -Angle::to_RADIANS(_rotationAccumulator.roll)); //Keep positive Roll CW, even though forward is -Z

            _data._orientation = _yawFixed   ? (_data._orientation * yaw)   : (yaw   * _data._orientation);
            _data._orientation = _pitchFixed ? (_data._orientation * pitch) : (pitch * _data._orientation);
            _data._orientation = _rollFixed  ? (_data._orientation * roll)  : (roll  * _data._orientation);
            _data._orientation.normalize();
        }

        _rotationAccumulator.reset();
        
        if ( followsTarget() )
        {
            _minRadius = std::max( _minRadius, 0.01f );
            if ( _minRadius > _maxRadius )
            {
                std::swap( _minRadius, _maxRadius );
            }
            CLAMP<F32>( _curRadius, _minRadius, _maxRadius );

            _data._eye = _targetTransform->getWorldPosition() + _offsetDir - worldForwardAxis() * _data._orientation * _curRadius;
        }

        // Reconstruct the view matrix.
        const quatf orientationInv = _data._orientation.inverse();
        _euler = Angle::to_DEGREES(_data._orientation.getEuler());


        if (!_movementLocked && _translationAccumulator.lengthSquared() > 0.f )
        {
            float3 right   = worldRightAxis()   * _data._orientation;
            float3 forward = worldForwardAxis() * _data._orientation;
            float3 up      = worldUpAxis()      * _data._orientation;

            if (mode() == Mode::FIRST_PERSON)
            {
                if (forward.y > 1.f - EPSILON_F32)
                { // Special case: Looking straight up
                    forward = -up;
                }
                else if (forward.y < -1.f + EPSILON_F32)
                { // Special case: Looking straight down
                    forward = up;
                }
                else if (right.y > 1.f - EPSILON_F32)
                {
                    right = up;
                }
                else if (right.y < -1.f + EPSILON_F32)
                {
                    right = -up;
                }

                // Project the forward and right into the world plane
                forward.y = 0.f;
                forward.normalize();

                right.y = 0.f;
                right.normalize();

                up = worldUpAxis();
            }

            forward *= _translationAccumulator.forward;
            up      *= _translationAccumulator.up;
            right   *= _translationAccumulator.right;

            _data._eye += forward + up + right;
        }
        
        _translationAccumulator.reset();

        _data._viewMatrix.set(orientationInv);
        _data._viewMatrix.setRow(3,
                                 -orientationInv.xAxis().dot(_data._eye),
                                 -orientationInv.yAxis().dot(_data._eye),
                                 -orientationInv.zAxis().dot(_data._eye),
                                1.f);

        if ( _reflectionActive )
        {
            _data._viewMatrix.reflect( _reflectionPlane );
            _data._eye = mat4<F32>( _reflectionPlane ) * _data._eye;
        }
        _data._viewMatrix.getInverse( _data._invViewMatrix );
        _viewMatrixDirty = false;
        _frustumDirty = true;

        return true;
    }

    bool Camera::updateFrustum()
    {
        if ( _frustumLocked )
        {
            return true;
        }
        if ( !_frustumDirty )
        {
            return false;
        }

        PROFILE_SCOPE_AUTO( Profiler::Category::GameLogic );

        _frustumLocked = true;
        updateLookAt();
        _frustumLocked = false;

        _data._frustumPlanes = _frustum.computePlanes( _viewProjectionMatrix );
        _frustumDirty = false;

        return true;
    }

    float3 Camera::unProject( const F32 winCoordsX, const F32 winCoordsY, const Rect<I32>& viewport ) const noexcept
    {
        PROFILE_SCOPE_AUTO( Profiler::Category::GameLogic );

        const F32 offsetWinCoordsX = winCoordsX - viewport.x;
        const F32 offsetWinCoordsY = winCoordsY - viewport.y;
        const I32 winWidth = viewport.z;
        const I32 winHeight = viewport.w;

        const float2 ndcSpace = 
        {
            offsetWinCoordsX / (winWidth  * 0.5f) - 1.0f,
            offsetWinCoordsY / (winHeight * 0.5f) - 1.0f
        };

        const float4 clipSpace =
        {
            ndcSpace.x,
            ndcSpace.y,
            0.f, //z
            1.f  //w
        };

        const mat4<F32> invProjMatrix = GetInverse( projectionMatrix() );

        const float2 tempEyeSpace = (invProjMatrix * clipSpace).xy;

        const float4 eyeSpace =
        {
            tempEyeSpace.x,
            tempEyeSpace.y,
            -1.f, // z
             0.f  // w
        };

        const float3 worldSpace = (worldMatrix() * eyeSpace).xyz;

        return Normalized( worldSpace );
    }

    float2 Camera::project( const float3& worldCoords, const Rect<I32>& viewport ) const noexcept
    {
        PROFILE_SCOPE_AUTO( Profiler::Category::GameLogic );

        const float2 winOffset = viewport.xy;

        const float2 winSize = viewport.zw;

        const float4 viewSpace = viewMatrix() * float4( worldCoords, 1.0f );

        const float4 clipSpace = projectionMatrix() * viewSpace;

        const F32 clampedClipW = std::max( clipSpace.w, EPSILON_F32 );

        const float2 ndcSpace = clipSpace.xy / clampedClipW;

        const float2 winSpace = (ndcSpace + 1.0f) * 0.5f * winSize;

        return winOffset + winSpace;
    }

    bool Camera::IsMirroredView( const mat4<F32>& viewMatrix ) noexcept
    {
        // mat4::det() is the determinant of the rotation and scale part
        return viewMatrix.det() < 0.f;
    }

    mat4<F32> Camera::ProjectionCropMatrix( const float4& ndcRect ) noexcept
    {
        const float2 halfSize = (ndcRect.zw - ndcRect.xy) * 0.5f;
        const float2 centre = (ndcRect.zw + ndcRect.xy) * 0.5f;

        // x' = (x - centre.x * w) / halfSize.x, likewise for y
        mat4<F32> ret;
        ret.identity();
        ret.m[0][0] = 1.f / halfSize.x;
        ret.m[1][1] = 1.f / halfSize.y;
        ret.m[3][0] = -centre.x / halfSize.x;
        ret.m[3][1] = -centre.y / halfSize.y;
        return ret;
    }

    mat4<F32> Camera::FullViewProjection( const CameraSnapshot& snapshot ) noexcept
    {
        const float4& crop = snapshot._projectionCrop;
        const float2 halfSize = (crop.zw - crop.xy) * 0.5f;
        const float2 centre = (crop.zw + crop.xy) * 0.5f;

        // The inverse of ProjectionCropMatrix
        mat4<F32> uncrop;
        uncrop.identity();
        uncrop.m[0][0] = halfSize.x;
        uncrop.m[1][1] = halfSize.y;
        uncrop.m[3][0] = centre.x;
        uncrop.m[3][1] = centre.y;

        return mat4<F32>::Multiply( uncrop, mat4<F32>::Multiply( snapshot._projectionMatrix, snapshot._viewMatrix ) );
    }

    mat4<F32> Camera::LookAt( const float3& eye, const float3& target, const float3& up ) noexcept
    {
        const float3 zAxis( Normalized( eye - target ) );
        const float3 xAxis( Normalized( Cross( up, zAxis ) ) );
        const float3 yAxis( Normalized( Cross( zAxis, xAxis ) ) );

        mat4<F32> ret;

        ret.m[0][0] =  xAxis.x;
        ret.m[1][0] =  xAxis.y;
        ret.m[2][0] =  xAxis.z;
        ret.m[3][0] = -xAxis.dot( eye );

        ret.m[0][1] =  yAxis.x;
        ret.m[1][1] =  yAxis.y;
        ret.m[2][1] =  yAxis.z;
        ret.m[3][1] = -yAxis.dot( eye );

        ret.m[0][2] =  zAxis.x;
        ret.m[1][2] =  zAxis.y;
        ret.m[2][2] =  zAxis.z;
        ret.m[3][2] = -zAxis.dot( eye );

        ret.m[0][3] = 0;
        ret.m[1][3] = 0;
        ret.m[2][3] = 0;
        ret.m[3][3] = 1;

        return ret;
    }

    void Camera::saveToXML( const XML::Node& pt ) const
    {
        const XML::Node node = pt.ensureChild( "camera" ).ensureChild( Util::MakeXMLSafe( resourceName() ) );

        node.ensureChild("reflectionPlane").ensureChild("normal").setAttribute("x", _reflectionPlane._normal.x);
        node.ensureChild("reflectionPlane").ensureChild("normal").setAttribute("y", _reflectionPlane._normal.y);
        node.ensureChild("reflectionPlane").ensureChild("normal").setAttribute("z", _reflectionPlane._normal.z);
        node.ensureChild("reflectionPlane").ensureChild("distance").setValue(_reflectionPlane._distance);
        node.ensureChild("reflectionPlane").ensureChild("active").setValue(_reflectionActive);
        node.ensureChild("rotationAccumulator").setAttribute("yaw", _rotationAccumulator.yaw);
        node.ensureChild("rotationAccumulator").setAttribute("pitch", _rotationAccumulator.pitch);
        node.ensureChild("rotationAccumulator").setAttribute("roll", _rotationAccumulator.roll);
        node.ensureChild("translationAccumulator").setAttribute("forward", _translationAccumulator.forward);
        node.ensureChild("translationAccumulator").setAttribute("right", _translationAccumulator.right);
        node.ensureChild("translationAccumulator").setAttribute("up", _translationAccumulator.up);
        node.ensureChild("pitchLimits").setAttribute("enabled", _pitchLimits._enabled);
        node.ensureChild("pitchLimits").setAttribute("min", _pitchLimits._limits.min);
        node.ensureChild("pitchLimits").setAttribute("max", _pitchLimits._limits.max);
        node.ensureChild("yawLimits").setAttribute("enabled", _yawLimits._enabled);
        node.ensureChild("yawLimits").setAttribute("min", _yawLimits._limits.min);
        node.ensureChild("yawLimits").setAttribute("max", _yawLimits._limits.max);
        node.ensureChild("rollLimits").setAttribute("enabled", _rollLimits._enabled);
        node.ensureChild("rollLimits").setAttribute("min", _rollLimits._limits.min);
        node.ensureChild("rollLimits").setAttribute("max", _rollLimits._limits.max);
        node.ensureChild("frustumLocked").setValue(_frustumLocked);
        node.ensureChild("euler").setAttribute("x", _euler.x);
        node.ensureChild("euler").setAttribute("y", _euler.y);
        node.ensureChild("euler").setAttribute("z", _euler.z);
        node.ensureChild("eye").setAttribute("x", _data._eye.x);
        node.ensureChild("eye").setAttribute("y", _data._eye.y);
        node.ensureChild("eye").setAttribute("z", _data._eye.z);
        node.ensureChild("orientation").setAttribute("x", _data._orientation._elements.x);
        node.ensureChild("orientation").setAttribute("y", _data._orientation._elements.y);
        node.ensureChild("orientation").setAttribute("z", _data._orientation._elements.z);
        node.ensureChild("orientation").setAttribute("w", _data._orientation._elements.w);
        node.ensureChild("aspectRatio").setValue(_data._aspectRatio);
        node.ensureChild("zPlanes").setAttribute("min", _data._zPlanes.min);
        node.ensureChild("zPlanes").setAttribute("max", _data._zPlanes.max);
        node.ensureChild("FoV").setValue(_data._fov);
        node.ensureChild("speedFactor").setAttribute("turn", _speedFactor.turn);
        node.ensureChild("speedFactor").setAttribute("move", _speedFactor.move);
        node.ensureChild("speedFactor").setAttribute("zoom", _speedFactor.zoom);
        node.ensureChild("yawFixed").setValue(_yawFixed);
        node.ensureChild("pitchFixed").setValue(_pitchFixed);
        node.ensureChild("rollFixed").setValue(_rollFixed);
        node.ensureChild("rotationLocked").setValue(_rotationLocked);
        node.ensureChild("movementLocked").setValue(_movementLocked);
        node.ensureChild("maxRadius").setValue(maxRadius());
        node.ensureChild("minRadius").setValue(minRadius());
        node.ensureChild("curRadius").setValue(curRadius());
        node.ensureChild("cameraRotation").setAttribute("x", _cameraRotation.x);
        node.ensureChild("cameraRotation").setAttribute("y", _cameraRotation.y);
        node.ensureChild("cameraRotation").setAttribute("z", _cameraRotation.z);
        node.ensureChild("offsetDir").setAttribute("x", _offsetDir.x);
        node.ensureChild("offsetDir").setAttribute("y", _offsetDir.y);
        node.ensureChild("offsetDir").setAttribute("z", _offsetDir.z);
    }

    void Camera::loadFromXML( const XML::Node& pt )
    {
        const XML::Node node = pt.child( "camera" ).child( Util::MakeXMLSafe( resourceName() ) );

        _reflectionPlane.set(
            node.child("reflectionPlane").child("normal").attribute("x", _reflectionPlane._normal.x),
            node.child("reflectionPlane").child("normal").attribute("y", _reflectionPlane._normal.y),
            node.child("reflectionPlane").child("normal").attribute("z", _reflectionPlane._normal.z),
            node.child("reflectionPlane").child("distance").value(_reflectionPlane._distance)
        );
        _reflectionActive = node.child("reflectionPlane").child("active").value(_reflectionActive);

        _rotationAccumulator.set(
            node.child("rotationAccumulator").attribute("yaw", _rotationAccumulator.yaw),
            node.child("rotationAccumulator").attribute("pitch", _rotationAccumulator.pitch),
            node.child("rotationAccumulator").attribute("roll", _rotationAccumulator.roll)
        );
        _translationAccumulator.set(
            node.child("translationAccumulator").attribute("forward", _translationAccumulator.forward),
            node.child("translationAccumulator").attribute("right", _translationAccumulator.right),
            node.child("translationAccumulator").attribute("up", _translationAccumulator.up)
        );
        _pitchLimits._enabled = node.child("pitchLimits").attribute("enabled", _pitchLimits._enabled);
        _pitchLimits._limits.set(
            node.child("pitchLimits").attribute("min", _pitchLimits._limits.min),
            node.child("pitchLimits").attribute("max", _pitchLimits._limits.max)
        );
        _yawLimits._enabled = node.child("yawLimits").attribute("enabled", _yawLimits._enabled);
        _yawLimits._limits.set(
            node.child("yawLimits").attribute("min", _yawLimits._limits.min),
            node.child("yawLimits").attribute("max", _yawLimits._limits.max)
        );
        _rollLimits._enabled = node.child("rollLimits").attribute("enabled", _rollLimits._enabled);
        _rollLimits._limits.set(
            node.child("rollLimits").attribute("min", _rollLimits._limits.min),
            node.child("rollLimits").attribute("max", _rollLimits._limits.max)
        );

        _frustumLocked = node.child("frustumLocked").value(_frustumLocked);
        _euler.set(
            node.child("euler").attribute("x", _euler.x),
            node.child("euler").attribute("y", _euler.y),
            node.child("euler").attribute("z", _euler.z)
        );
        _data._eye.set(
            node.child("eye").attribute("x", _data._eye.x),
            node.child("eye").attribute("y", _data._eye.y),
            node.child("eye").attribute("z", _data._eye.z)
        );
        _data._orientation.set(
            node.child("orientation").attribute("x", _data._orientation._elements.x),
            node.child("orientation").attribute("y", _data._orientation._elements.y),
            node.child("orientation").attribute("z", _data._orientation._elements.z),
            node.child("orientation").attribute("w", _data._orientation._elements.w)
        );
        _data._zPlanes.set(
            node.child("zPlanes").attribute("min", _data._zPlanes.min),
            node.child("zPlanes").attribute("max", _data._zPlanes.max)
        );
        _data._aspectRatio = node.child("aspectRatio").value(_data._aspectRatio);
        _data._fov = node.child("FoV").value(_data._fov);


        _speedFactor.turn = node.child("speedFactor").attribute("turn", _speedFactor.turn);
        _speedFactor.move = node.child("speedFactor").attribute("move", _speedFactor.move);
        _speedFactor.zoom = node.child("speedFactor").attribute("zoom", _speedFactor.zoom);
        _yawFixed = node.child("yawFixed").value(_yawFixed);
        _pitchFixed = node.child("pitchFixed").value(_pitchFixed);
        _rollFixed = node.child("rollFixed").value(_rollFixed);
        _rotationLocked = node.child("rotationLocked").value(_rotationLocked);
        _movementLocked = node.child("movementLocked").value(_movementLocked);
        maxRadius( node.child("maxRadius").value(maxRadius()) );
        minRadius( node.child("minRadius").value(minRadius()) );
        curRadius( node.child("curRadius").value(curRadius()) );
        _cameraRotation.set(
            node.child("cameraRotation").attribute("x", _cameraRotation.x),
            node.child("cameraRotation").attribute("y", _cameraRotation.y),
            node.child("cameraRotation").attribute("z", _cameraRotation.z)
        );
        _offsetDir.set(
            node.child("offsetDir").attribute("x", _offsetDir.x),
            node.child("offsetDir").attribute("y", _offsetDir.y),
            node.child("offsetDir").attribute("z", _offsetDir.z)
        );
        requestProjectionRebuild();
        _viewMatrixDirty = _frustumDirty = true;
    }

} //namespace Divide
