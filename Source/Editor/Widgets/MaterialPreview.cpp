// Copyright (c) 2026 DIVIDE-Studio

#include "Headers/MaterialPreview.h"

#include "Core/Headers/PlatformContext.h"
#include "Core/Resources/Headers/ResourceCache.h"
#include "ECS/Components/Headers/AnimationComponent.h"
#include "ECS/Components/Headers/DirectionalLightComponent.h"
#include "ECS/Components/Headers/RenderingComponent.h"
#include "ECS/Components/Headers/TransformComponent.h"
#include "Editor/Headers/Editor.h"
#include "Editor/Headers/Utils.h"
#include "Editor/Widgets/DockedWindows/Headers/NodePreviewWindow.h"
#include "Editor/Widgets/Headers/ImGuiExtensions.h"
#include "Geometry/Material/Headers/MaterialAppearance.h"
#include "Geometry/Shapes/Headers/SubMesh.h"
#include "Geometry/Shapes/Predefined/Headers/Box3D.h"
#include "Geometry/Shapes/Predefined/Headers/Quad3D.h"
#include "Geometry/Shapes/Predefined/Headers/Sphere3D.h"
#include "Graphs/Headers/SceneGraph.h"
#include "Platform/Video/Headers/GFXDevice.h"
#include "Platform/Video/Headers/GFXRTPool.h"
#include "Platform/Video/Shaders/Headers/ShaderProgram.h"
#include "Platform/Video/Textures/Headers/Texture.h"
#include "Rendering/Camera/Headers/Camera.h"
#include "Rendering/Camera/Headers/CameraTrack.h"
#include "Rendering/Lighting/Headers/LightPool.h"
#include "Scenes/Headers/Scene.h"
#include "Scenes/Headers/SceneEnvironmentProbePool.h"
#include "Scenes/Headers/SceneShaderData.h"
#include "Utility/Headers/Localization.h"

#include <IconsForkAwesome.h>

namespace Divide
{
    namespace
    {
        constexpr U64 SHAPE_KEYS[] =
        {
            _ID( "EDITOR_MAT_PREVIEW_SHAPE_SPHERE" ),
            _ID( "EDITOR_MAT_PREVIEW_SHAPE_CUBE" ),
            _ID( "EDITOR_MAT_PREVIEW_SHAPE_PLANE" ),
            _ID( "EDITOR_MAT_PREVIEW_SHAPE_OWN_MESH" )
        };
        static_assert( std::size( SHAPE_KEYS ) == to_base( MaterialPreview::Shape::COUNT ) );

        constexpr U64 BACKGROUND_KEYS[] =
        {
            _ID( "EDITOR_MAT_PREVIEW_BG_GREY" ),
            _ID( "EDITOR_MAT_PREVIEW_BG_BLACK" ),
            _ID( "EDITOR_MAT_PREVIEW_BG_WHITE" ),
            _ID( "EDITOR_MAT_PREVIEW_BG_CHECKER" )
        };
        static_assert( std::size( BACKGROUND_KEYS ) == to_base( MaterialPreview::Background::COUNT ) );

        constexpr U64 LIGHTING_KEYS[] =
        {
            _ID( "EDITOR_MAT_PREVIEW_LIGHT_STUDIO" ),
            _ID( "EDITOR_MAT_PREVIEW_LIGHT_SCENE" )
        };
        static_assert( std::size( LIGHTING_KEYS ) == to_base( MaterialPreview::Lighting::COUNT ) );

        constexpr U32 NODE_COMPONENTS = to_base( ComponentType::TRANSFORM ) | to_base( ComponentType::BOUNDS ) | to_base( ComponentType::RENDERING );

        /// All but what only matters in a scene
        constexpr U64 PREVIEWED_SETTINGS = ~( MaterialSettingBit( MaterialSetting::RECEIVES_SHADOWS ) |
                                              MaterialSettingBit( MaterialSetting::DECAL_LAYERS ) |
                                              MaterialSettingBit( MaterialSetting::REFLECTOR_TYPE ) |
                                              MaterialSettingBit( MaterialSetting::REFRACTOR_TYPE ) );

        [[nodiscard]] SceneNodeHandle CreateShape( const MaterialPreview::Shape shape )
        {
            if ( shape == MaterialPreview::Shape::SPHERE )
            {
                ResourceDescriptor<Sphere3D> sphere( "MaterialPreviewSphere" );
                sphere.ID( 64u );
                sphere.enumValue( Util::FLOAT_TO_UINT( 1.f ) );
                return FromHandle( CreateResource( sphere ) );
            }

            const bool isCube = shape == MaterialPreview::Shape::CUBE;
            const float3 size = isCube ? float3{ 1.25f } : float3{ 1.6f, 1.6f, 0.02f };
            ResourceDescriptor<Box3D> box( isCube ? "MaterialPreviewCube" : "MaterialPreviewPlane" );
            box.data( { Util::FLOAT_TO_UINT( size.x ), Util::FLOAT_TO_UINT( size.y ), Util::FLOAT_TO_UINT( size.z ) } );
            return FromHandle( CreateResource( box ) );
        }

        /// The node of the mesh that the submesh belongs to
        [[nodiscard]] const SceneGraphNode* MeshNode( const SceneGraphNode& subMeshNode )
        {
            const SceneNode* mesh = subMeshNode.getNode<SubMesh>().parentMesh();
            const SceneGraphNode* node = subMeshNode.parent();
            while ( node != nullptr && &node->getNode() != mesh )
            {
                node = node->parent();
            }
            return node;
        }

        /// Stays the same while the object turns
        [[nodiscard]] F32 OwnMeshRadius( const SceneGraphNode& node )
        {
            return ( node.getNode().getBounds().getHalfExtent() * node.get<TransformComponent>()->getWorldScale() ).length();
        }

        [[nodiscard]] bool HasOwnMesh( const SceneGraphNode& node )
        {
            const SceneNodeType type = node.getNode().type();
            if ( !IsPrimitive( type ) && ( type != SceneNodeType::TYPE_SUBMESH || MeshNode( node ) == nullptr ) )
            {
                return false;
            }
            const F32 radius = OwnMeshRadius( node );
            return std::isfinite( radius ) && radius > EPSILON_F32;
        }

        /// Turned and scaled like the object, with its centre at the origin
        [[nodiscard]] TransformValues OwnMeshPose( const SceneGraphNode& node )
        {
            const TransformComponent& transform = *node.get<TransformComponent>();
            TransformValues pose{ ._orientation = transform.getWorldOrientation(), ._scale = transform.getWorldScale() };
            BoundingBox bounds{};
            bounds.transform( node.getNode().getBounds(), mat4<F32>{ pose._translation, pose._scale, pose._orientation.getConjugate() } );
            pose._translation = -bounds.getCenter();
            return pose;
        }

        [[nodiscard]] bool IsSamePose( const TransformValues& a, const TransformValues& b )
        {
            // Quaternions count as equal up to 0.1 degrees apart, which shows when an object turns slowly
            return a._orientation._elements == b._orientation._elements && a._translation == b._translation && a._scale == b._scale;
        }

        [[nodiscard]] float4 SunLight( const Scene& scene )
        {
            const Light* sun = scene.dayNightData()._sunLight;
            if ( sun == nullptr || !scene.lightPool()->isLit( *sun ) )
            {
                return { 0.f, 0.f, 0.f, 1.f };
            }
            // The pool still has the light of the last frame
            return { sun->getDiffuseColour() * scene.lightingFrame().resolve( sun->getGUID(), sun->intensity() )._intensity, 1.f };
        }

        template<typename T>
        [[nodiscard]] SceneNodeHandle Share( const SceneGraphNode& node )
        {
            const Handle<SceneNode> handle = node.handle()._handle;
            return FromSharedHandle( Handle<T>{ ._generation = handle._generation, ._index = handle._index } );
        }

        [[nodiscard]] bool WaitsForImages( const Material& material )
        {
            for ( U8 i = 0u; i < to_base( TextureSlot::COUNT ); ++i )
            {
                const Handle<Texture> image = material.getTexture( static_cast<TextureSlot>( i ) );
                if ( image == INVALID_HANDLE<Texture> )
                {
                    continue;
                }

                if ( IsLoading( ResourceCache::Inspect( image )._state ) )
                {
                    return true;
                }
            }
            return false;
        }
    }

    MaterialPreview::MaterialPreview( Editor& editor )
        : _editor( editor )
        , _camera( Camera::CreateCamera( "Material Preview Camera", Camera::Mode::ORBIT ) )
    {
        _camera->fromCamera( *Camera::GetUtilityCamera( Camera::UtilityCamera::DEFAULT ) );
        _camera->followsSimulationPause( false );
        resetCamera();
    }

    MaterialPreview::~MaterialPreview()
    {
        DIVIDE_ASSERT( _node == nullptr );
        for ( RenderTargetHandle& target : _targets )
        {
            if ( target._rt != nullptr )
            {
                DIVIDE_EXPECTED_CALL( _editor.context().gfx().renderTargetPool().deallocateRT( target ) );
            }
        }
        DestroyResource( _checkerShader );
        Camera::DestroyCamera( _camera );
    }

    void MaterialPreview::draw( SceneGraphNode& owner, const Material& material, const MaterialAppearance& saved )
    {
        _sceneGraph = owner.sceneGraph();
        _ownerGUID = owner.getGUID();
        _hasOwnMesh = HasOwnMesh( owner );
        _resizable = !ImGui::IsMouseDown( ImGuiMouseButton_Left ); // A new target for every step of a splitter drag is slow
        if ( std::exchange( _nextRendered, false ) && !_shaderPending )
        {
            _shown = 1u - _shown;
            _hasPicture = true;
        }

        const bool compareFromToolbar = drawToolbar();
        const bool compareFromPicture = drawPicture();
        if ( !_drawn )
        {
            return;
        }
        if ( _look == nullptr || _look->changedSettings( material ) != 0u )
        {
            _look = std::make_unique<const MaterialAppearance>( material );
        }
        dress( compareFromToolbar || compareFromPicture ? saved : *_look );
    }

    bool MaterialPreview::drawToolbar()
    {
        const F32 comboWidth = ImGui::GetFontSize() * 6.5f;
        const Shape shown = shownShape();
        ImGui::SetNextItemWidth( comboWidth );
        if ( Util::BeginCombo( "##shape", Locale::Get( SHAPE_KEYS[to_base( shown )], false ) ) )
        {
            for ( U8 i = 0u; i < to_base( Shape::COUNT ); ++i )
            {
                const Shape shape = static_cast<Shape>( i );
                ImGui::BeginDisabled( shape == Shape::OWN_MESH && !_hasOwnMesh );
                if ( ImGui::Selectable( Locale::Get( SHAPE_KEYS[i], false ), shape == shown ) )
                {
                    _shape = shape;
                }
                ImGui::EndDisabled();
                if ( shape == Shape::OWN_MESH )
                {
                    ImGui::SetItemTooltip( "%s", _hasOwnMesh ? LOCALE_TEXT( "EDITOR_MAT_PREVIEW_TIP_OWN_MESH" )
                                                             : LOCALE_TEXT( "EDITOR_MAT_PREVIEW_TIP_OWN_MESH_UNAVAILABLE" ) );
                }
            }
            ImGui::EndCombo();
        }

        Util::SameLineIfRoom( comboWidth );
        const char* backgroundNames[] =
        {
            Locale::Get( BACKGROUND_KEYS[0], false ),
            Locale::Get( BACKGROUND_KEYS[1], false ),
            Locale::Get( BACKGROUND_KEYS[2], false ),
            Locale::Get( BACKGROUND_KEYS[3], false )
        };
        static_assert( std::size( backgroundNames ) == to_base( Background::COUNT ) );
        I32 background = to_I32( _background );
        ImGui::SetNextItemWidth( comboWidth );
        if ( Util::Combo( "##background", &background, backgroundNames, to_I32( std::size( backgroundNames ) ) ) )
        {
            _background = static_cast<Background>( background );
            redraw();
        }
        ImGui::SetItemTooltip( "%s", LOCALE_TEXT( "EDITOR_MAT_PREVIEW_TIP_BACKGROUND" ) );

        Util::SameLineIfRoom( comboWidth );
        const char* lightingNames[] =
        {
            Locale::Get( LIGHTING_KEYS[0], false ),
            Locale::Get( LIGHTING_KEYS[1], false )
        };
        static_assert( std::size( lightingNames ) == to_base( Lighting::COUNT ) );
        I32 lighting = to_I32( _lighting );
        ImGui::SetNextItemWidth( comboWidth );
        if ( Util::Combo( "##lighting", &lighting, lightingNames, to_I32( std::size( lightingNames ) ) ) )
        {
            _lighting = static_cast<Lighting>( lighting );
            redraw();
        }
        ImGui::SetItemTooltip( "%s", LOCALE_TEXT( "EDITOR_MAT_PREVIEW_TIP_LIGHTING" ) );

        const char* compareText = LOCALE_TEXT( "EDITOR_MAT_PREVIEW_COMPARE" );
        Util::SameLineIfRoom( ImGui::CalcTextSize( compareText ).x + ImGui::GetStyle().FramePadding.x * 2.f );
        ImGui::Button( ImGui::LocalisedLabel( compareText, "Compare" ).c_str() );
        const bool comparing = ImGui::IsItemActive();
        if ( !comparing )
        {
            ImGui::SetItemTooltip( "%s", LOCALE_TEXT( "EDITOR_MAT_PREVIEW_TIP_COMPARE" ) );
        }

        Util::SameLineIfRoom( ImGui::CalcTextSize( ICON_FK_QUESTION_CIRCLE ).x );
        ImGui::TextDisabled( ICON_FK_QUESTION_CIRCLE );
        ImGui::SetItemTooltip( "%s", LOCALE_TEXT( "EDITOR_MAT_PREVIEW_TIP_CONTROLS" ) );
        return comparing;
    }

    bool MaterialPreview::drawPicture()
    {
        ImVec2 size = ImGui::GetContentRegionAvail();
        size.y = std::min( size.y, size.x ); // A tall picture distorts the shape
        if ( size.x < 1.f || size.y < 1.f )
        {
            return false;
        }

        _drawn = true;
        const F32 scale = std::min( 1.f, std::sqrt( Config::EditorPreview::MAX_MATERIAL_PIXELS / ( size.x * size.y ) ) );
        _size.set( to_U16( std::max( size.x * scale, 1.f ) ), to_U16( std::max( size.y * scale, 1.f ) ) );
        _checkerCell = ImGui::GetFontSize() * scale;
        const ImVec2 min = ImGui::GetCursorScreenPos();
        ImGui::InvisibleButton( "##picture", size );
        const bool hovered = ImGui::IsItemHovered();
        const bool active = ImGui::IsItemActive();
        ImGui::SetItemKeyOwner( ImGuiKey_MouseWheelY );
        ImGui::SetItemKeyOwner( ImGuiKey_Space );

        const ImGuiIO& io = ImGui::GetIO();
        if ( active && ( io.MouseDelta.x != 0.f || io.MouseDelta.y != 0.f ) )
        {
            NodePreviewWindow::OrbitCamera( *_camera, io.MouseDelta.x, io.MouseDelta.y );
            redraw();
        }
        if ( hovered && io.MouseWheel != 0.f )
        {
            NodePreviewWindow::ZoomCamera( *_camera, to_I32( io.MouseWheel ) );
            redraw();
        }
        if ( hovered && ImGui::IsMouseDoubleClicked( ImGuiMouseButton_Left ) )
        {
            resetCamera();
        }

        if ( _hasPicture )
        {
            const Handle<Texture> image = _targets[_shown]._rt->getAttachment( RTAttachmentType::COLOUR )->texture();
            NodePreviewWindow::DrawImage( *ImGui::GetWindowDrawList(), image, min, ImVec2( min.x + size.x, min.y + size.y ) );
        }
        return hovered && ImGui::IsKeyDown( ImGuiKey_Space );
    }

    void MaterialPreview::dress( const MaterialAppearance& look )
    {
        if ( _node == nullptr )
        {
            return;
        }

        Material& material = *Get( _node->get<RenderingComponent>()->getMaterialInstance() );
        const U64 changes = look.changedSettings( material ) & PREVIEWED_SETTINGS;
        if ( changes != 0u )
        {
            look.applyTo( material, changes );
            redraw();
        }
        else if ( _shaderPending || material.updatePending() || WaitsForImages( material ) )
        {
            redraw();
        }
    }

    void MaterialPreview::redraw() noexcept
    {
        _rendersLeft = Config::EditorPreview::RENDERS_PER_CHANGE;
    }

    void MaterialPreview::resetCamera()
    {
        _camera->setOrientation( CameraOrientation( 30.f, 20.f, 0.f ) );
        _frameShape = true;
        redraw();
    }

    MaterialPreview::Shape MaterialPreview::shownShape() const noexcept
    {
        return _shape == Shape::OWN_MESH && !_hasOwnMesh ? Shape::SPHERE : _shape;
    }

    void MaterialPreview::updateNode()
    {
        const Shape shape = shownShape();
        const SceneGraphNode* owner = shape == Shape::OWN_MESH ? _sceneGraph->findNodeByGUID( _ownerGUID ) : nullptr;
        if ( shape == Shape::OWN_MESH && owner == nullptr )
        {
            return;
        }

        const F32 previousRadius = _radius;
        const bool sameMesh = owner == nullptr || ( _shownOwnerGUID == _ownerGUID && _meshBounds == owner->getNode().getBounds() );
        if ( _node == nullptr || _nodeShape != shape || !sameMesh )
        {
            if ( owner != nullptr )
            {
                showOwnMesh( *owner );
            }
            else
            {
                SceneGraphNodeDescriptor descriptor{};
                descriptor._nodeHandle = CreateShape( shape );
                createNode( descriptor );
                _radius = Config::EditorPreview::MATERIAL_SHAPE_RADIUS;
            }
            _nodeShape = shape;
            redraw();
        }
        if ( owner != nullptr )
        {
            followOwner( *owner );
        }
        _frameShape = _frameShape || _radius != previousRadius;
    }

    void MaterialPreview::createNode( SceneGraphNodeDescriptor& descriptor )
    {
        destroyNode();
        descriptor._name = "MaterialPreview";
        descriptor._componentMask |= NODE_COMPONENTS;
        _node = _sceneGraph->createDetachedNode( descriptor );
    }

    void MaterialPreview::showOwnMesh( const SceneGraphNode& owner )
    {
        SceneNodeHandle heldMesh{};
        SceneGraphNodeDescriptor descriptor{};
        const SceneNodeType type = owner.getNode().type();
        if ( type == SceneNodeType::TYPE_SUBMESH )
        {
            heldMesh = Share<Mesh>( *MeshNode( owner ) );
            descriptor._nodeHandle = Share<SubMesh>( owner );
            descriptor._componentMask = owner.getNode<SubMesh>().boneCount() > 0u ? to_base( ComponentType::ANIMATION ) : 0u;
        }
        else
        {
            descriptor._nodeHandle = type == SceneNodeType::TYPE_BOX_3D    ? Share<Box3D>( owner )
                                     : type == SceneNodeType::TYPE_QUAD_3D ? Share<Quad3D>( owner )
                                                                           : Share<Sphere3D>( owner );
        }
        createNode( descriptor );
        _heldMesh = MOV( heldMesh );
        _shownOwnerGUID = _ownerGUID;
        _meshBounds = owner.getNode().getBounds();
        if ( AnimationComponent* animation = _node->get<AnimationComponent>(); animation != nullptr )
        {
            animation->holdAnimationAt( 0.f );
        }
    }

    void MaterialPreview::followOwner( const SceneGraphNode& owner )
    {
        _radius = OwnMeshRadius( owner );

        const TransformValues pose = OwnMeshPose( owner );
        TransformComponent& transform = *_node->get<TransformComponent>();
        const bool arrived = IsSamePose( transform.world()._values, pose );
        if ( !arrived )
        {
            transform.setTransform( pose );
        }
        if ( !arrived || !IsSamePose( transform.world()._previousValues, pose ) ) // Drawing blends between the two
        {
            redraw();
        }

        const AnimationComponent* played = owner.get<AnimationComponent>();
        AnimationComponent* animation = _node->get<AnimationComponent>();
        if ( played != nullptr && animation != nullptr && played->animationIndex() != animation->animationIndex() )
        {
            auto ret = animation->playAnimation( played->animationIndex() );
            DIVIDE_UNUSED( ret );
            redraw();
        }
    }

    void MaterialPreview::followSceneLight()
    {
        const float4 light = SunLight( _sceneGraph->parentScene() );
        const float3& direction = _editor.context().gfx().sceneData()->sunDirection(); // The shaders get it a tick after the scene
        const U32 skyRevision = SceneEnvironmentProbePool::SkyLightRevision();
        if ( light != _sceneLight || direction != _sunDirection || skyRevision != _skyLightRevision )
        {
            _sceneLight = light;
            _sunDirection = direction;
            _skyLightRevision = skyRevision;
            redraw();
        }
    }

    void MaterialPreview::destroyNode()
    {
        if ( _node != nullptr )
        {
            _sceneGraph->destroySceneGraphNode( _node );
        }
        if ( _heldMesh._deleter )
        {
            _heldMesh._deleter();
            _heldMesh = {};
        }
    }

    const Pipeline* MaterialPreview::checkerPipeline()
    {
        if ( _checkerShader == INVALID_HANDLE<ShaderProgram> )
        {
            ShaderProgramDescriptor shader{};
            shader._modules.emplace_back( ShaderModuleDescriptor{ ShaderType::VERTEX, "baseVertexShaders.glsl", "FullScreenQuad" } );
            shader._modules.emplace_back( ShaderModuleDescriptor{ ShaderType::FRAGMENT, "previewChecker.glsl" } );
            shader._globalDefines.emplace_back( "cellSize PushData0[0].x" );
            _checkerShader = CreateResource( ResourceDescriptor<ShaderProgram>( "PreviewChecker", shader ) );

            if ( ResourceCache::Inspect( _checkerShader )._state == ResourceState::RES_LOADED )
            {
                PipelineDescriptor pipeline{};
                pipeline._stateBlock = _editor.context().gfx().get2DStateBlock();
                pipeline._shaderProgramHandle = _checkerShader;
                pipeline._primitiveTopology = PrimitiveTopology::TRIANGLES;
                _checkerPipeline = _editor.context().gfx().newPipeline( pipeline );
            }
        }
        return _checkerPipeline;
    }

    void MaterialPreview::release()
    {
        destroyNode();
        _look.reset();
        _sceneGraph = nullptr;
        _drawn = false;
        _hasPicture = false;
        _nextRendered = false;
    }

    void MaterialPreview::frameEnded()
    {
        if ( !std::exchange( _drawn, false ) )
        {
            if ( _framesHidden < Config::EditorPreview::FRAMES_KEPT_HIDDEN && ++_framesHidden == Config::EditorPreview::FRAMES_KEPT_HIDDEN )
            {
                release();
                for ( const RenderTargetHandle& target : _targets )
                {
                    if ( target._rt != nullptr )
                    {
                        target._rt->resize( 1u, 1u );
                    }
                }
            }
            return;
        }

        _framesHidden = 0u;
        if ( _targets[0]._rt == nullptr )
        {
            _targets = { _editor.createPreviewTarget( "Material_Preview_0" ), _editor.createPreviewTarget( "Material_Preview_1" ) };
        }
        RenderTarget& next = *_targets[1u - _shown]._rt;
        RenderTarget& shown = *_targets[_shown]._rt;
        const bool outdated = _size != next.getResolution() || _size != shown.getResolution();
        if ( outdated && ( _resizable || !_hasPicture ) )
        {
            next.resize( _size.x, _size.y );
            if ( !_hasPicture )
            {
                shown.resize( _size.x, _size.y );
            }
            NodePreviewWindow::ResizeCamera( *_camera, to_F32( _size.x ) / _size.y );
            redraw();
        }

        updateNode();
        if ( _lighting == Lighting::SCENE )
        {
            followSceneLight();
        }
    }

    bool MaterialPreview::needsRender() const noexcept
    {
        if ( _node == nullptr || _rendersLeft == 0u || _framesHidden > 0u )
        {
            return false;
        }
        return _node->get<TransformComponent>()->world()._historyInitialized; // A new node has no place before its first update
    }

    PreviewView MaterialPreview::nextView()
    {
        --_rendersLeft;
        _nextRendered = true;
        _shaderPending = false;
        NodePreviewWindow::UpdateCamera( *_camera, VECTOR3_ZERO, _radius, std::exchange( _frameShape, false ) );
        const FColour3 colour = _background == Background::BLACK   ? FColour3{ 0.f, 0.f, 0.f }
                                : _background == Background::WHITE ? FColour3{ 1.f, 1.f, 1.f }
                                                                   : _editor.nodePreviewBGColour();
        return PreviewView
        {
            ._camera = _camera,
            ._detachedRoot = _node,
            ._nodeGUID = _node->getGUID(),
            ._target = _targets[1u - _shown]._targetID,
            ._background = colour,
            ._checker = _background == Background::CHECKER ? checkerPipeline() : nullptr,
            ._checkerCell = _checkerCell,
            ._light = _lighting == Lighting::SCENE ? SunLight( _sceneGraph->parentScene() ) : float4{ VECTOR4_ZERO },
            ._pendingShaderOut = &_shaderPending
        };
    }
} //namespace Divide
