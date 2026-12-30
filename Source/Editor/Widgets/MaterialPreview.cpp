// Copyright (c) 2026 DIVIDE-Studio

#include "Headers/MaterialPreview.h"

#include "Core/Headers/PlatformContext.h"
#include "Core/Resources/Headers/ResourceCache.h"
#include "ECS/Components/Headers/RenderingComponent.h"
#include "Editor/Headers/Editor.h"
#include "Editor/Headers/Utils.h"
#include "Editor/Widgets/DockedWindows/Headers/NodePreviewWindow.h"
#include "Editor/Widgets/Headers/ImGuiExtensions.h"
#include "Geometry/Material/Headers/MaterialAppearance.h"
#include "Geometry/Shapes/Predefined/Headers/Box3D.h"
#include "Geometry/Shapes/Predefined/Headers/Sphere3D.h"
#include "Graphs/Headers/SceneGraph.h"
#include "Platform/Video/Headers/GFXDevice.h"
#include "Platform/Video/Headers/GFXRTPool.h"
#include "Platform/Video/Textures/Headers/Texture.h"
#include "Rendering/Camera/Headers/Camera.h"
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
            _ID( "EDITOR_MAT_PREVIEW_SHAPE_PLANE" )
        };
        static_assert( std::size( SHAPE_KEYS ) == to_base( MaterialPreview::Shape::COUNT ) );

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
        Camera::DestroyCamera( _camera );
    }

    void MaterialPreview::draw( SceneGraph& sceneGraph, const Material& material, const MaterialAppearance& saved )
    {
        _sceneGraph = &sceneGraph;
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
        I32 shape = to_I32( _shape );
        const char* shapeNames[] =
        {
            Locale::Get( SHAPE_KEYS[0], false ),
            Locale::Get( SHAPE_KEYS[1], false ),
            Locale::Get( SHAPE_KEYS[2], false )
        };
        static_assert( std::size( shapeNames ) == to_base( MaterialPreview::Shape::COUNT ) );
        ImGui::SetNextItemWidth( ImGui::GetFontSize() * 6.f );
        if ( Util::Combo( "##shape", &shape, shapeNames, to_I32( std::size( shapeNames ) ) ) )
        {
            _shape = static_cast<Shape>( shape );
        }

        ImGui::SameLine();
        ImGui::Button( ImGui::LocalisedLabel( LOCALE_TEXT( "EDITOR_MAT_PREVIEW_COMPARE" ), "Compare" ).c_str() );
        const bool comparing = ImGui::IsItemActive();
        if ( !comparing )
        {
            ImGui::SetItemTooltip( "%s", LOCALE_TEXT( "EDITOR_MAT_PREVIEW_TIP_COMPARE" ) );
        }

        ImGui::SameLine();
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
            NodePreviewWindow::ZoomCamera( *_camera, io.MouseWheel > 0.f ? 1 : -1 );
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
        _camera->setRotation( 30.f, -20.f );
        _frameShape = true;
        redraw();
    }

    void MaterialPreview::destroyNode()
    {
        if ( _node != nullptr )
        {
            _sceneGraph->destroySceneGraphNode( _node );
        }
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

        if ( _node == nullptr || _nodeShape != _shape )
        {
            destroyNode();
            _nodeShape = _shape;
            SceneGraphNodeDescriptor descriptor{};
            descriptor._name = "MaterialPreview";
            descriptor._nodeHandle = CreateShape( _shape );
            descriptor._componentMask = to_base( ComponentType::TRANSFORM ) | to_base( ComponentType::BOUNDS ) | to_base( ComponentType::RENDERING );
            _node = _sceneGraph->createDetachedNode( descriptor );
            redraw();
        }
    }

    bool MaterialPreview::needsRender() const noexcept
    {
        return _node != nullptr && _rendersLeft > 0u && _framesHidden == 0u;
    }

    PreviewView MaterialPreview::nextView()
    {
        --_rendersLeft;
        _nextRendered = true;
        _shaderPending = false;
        NodePreviewWindow::UpdateCamera( *_camera, VECTOR3_ZERO, Config::EditorPreview::MATERIAL_SHAPE_RADIUS, std::exchange( _frameShape, false ) );
        return PreviewView
        {
            ._camera = _camera,
            ._detachedRoot = _node,
            ._nodeGUID = _node->getGUID(),
            ._target = _targets[1u - _shown]._targetID,
            ._pendingShaderOut = &_shaderPending
        };
    }
} //namespace Divide
