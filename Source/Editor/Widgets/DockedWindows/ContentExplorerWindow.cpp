

#include "Headers/ContentExplorerWindow.h"

#include "Editor/Headers/Editor.h"
#include "Editor/Headers/NodeCreator.h"
#include "Editor/Headers/Utils.h"
#include "Core/Headers/Kernel.h"
#include "Managers/Headers/ProjectManager.h"
#include "Core/Headers/PlatformContext.h"
#include "Core/Resources/Headers/ResourceCache.h"

#include "Rendering/Camera/Headers/Camera.h"
#include "Platform/File/Headers/FileManagement.h"
#include "Platform/Video/Textures/Headers/Texture.h"
#include "Geometry/Shapes/Headers/Mesh.h"
#include "Graphs/Headers/SceneGraph.h"
#include "Graphs/Headers/SceneGraphNode.h"
#include "Graphs/Headers/SceneNode.h"
#include "Scenes/Headers/Scene.h"
#include "Scenes/Headers/SceneAssetIdentity.h"

#include <IconsForkAwesome.h>
#include <imgui_internal.h>
#include <imgui_stdlib.h>
#include "Utility/Headers/Localization.h"

namespace Divide {
    namespace {
        constexpr size_t MAX_SEARCH_RESULTS = 200u;

        constexpr const char* g_extensions[] = {
            "glsl", "cmn", "frag", "vert", "cmp", "geom", "tesc", "tese",  //Shaders
            "ogg", "wav", //Sounds
            "luau", //Scripts
            "layout", "looknfeel", "scheme", "xsd", "imageset", "xcf", "txt", "anims",  //CEGUI
            "ttf", "font", //Fonts
            "mtl", "md5anim", "bvh",  //Geometry support
            "xml" //General
        };

        constexpr const char* g_imageExtensions[] = {
            "png", "jpg", "jpeg", "tga", "bmp", "raw", "dds"
        };

        constexpr const char* g_soundExtensions[] = {
           "wav", "ogg", "mp3", "mid"
        };

        constexpr const char* g_shaderExtensions[] = {
           "glsl", "vert", "frag", "geom", "comp", "cmn", "tesc", "tese"
        };

        bool IsValidFile(const ResourcePath& name)
        {
            for (const char* extension : g_extensions)
            {
                if (hasExtension(name, extension))
                {
                    return true;
                }
            }
            for (const char* extension : g_geometryExtensions)
            {
                if (hasExtension(name, extension))
                {
                    return true;
                }
            }
            for (const char* extension : g_imageExtensions)
            {
                if (hasExtension(name, extension))
                {
                    return true;
                }
            } 
            for (const char* extension : g_soundExtensions)
            {
                if (hasExtension(name, extension))
                {
                    return true;
                }
            }

            return false;
        }

        const Directory* FindDirectory( const Directory& dir, const ResourcePath& path )
        {
            if ( dir._path == path )
            {
                return &dir;
            }

            for ( const Directory_uptr& child : dir._children )
            {
                const Directory* match = FindDirectory( *child, path );
                if ( match != nullptr )
                {
                    return match;
                }
            }

            return nullptr;
        }
    }

    ContentExplorerWindow::ContentExplorerWindow(Editor& parent, const Descriptor& descriptor)
        : DockedWindow(parent, descriptor)
    {
        _geometryIcons.fill( INVALID_HANDLE<Texture> );
    }

    ContentExplorerWindow::~ContentExplorerWindow()
    {
        clearPreview();
        // Wait for any in-flight preview loader task and its completion callback (including failure paths) before destroying the handle.
        while ( _pendingPreviewLoadTasks.load( std::memory_order_acquire ) != 0u )
        {
            PlatformContextIdleCall();
            std::this_thread::yield();
        }
        frameEnded();
        if ( _pendingPreviewMesh != INVALID_HANDLE<Mesh> )
        {
            [[maybe_unused]] const bool ready = WaitForReady( Get( _pendingPreviewMesh ) );
            DestroyResource( _pendingPreviewMesh );
        }
        _discardPendingMesh = false;
        DestroyResource( _fileIcon );
        DestroyResource( _soundIcon );
        DestroyResource( _shaderIcon );
        for ( Handle<Texture>& icon : _geometryIcons )
        {
            DestroyResource( icon );
        }
        for ( auto& icon : _loadedTextures)
        {
            DestroyResource( icon.second );
        }
    }

    void ContentExplorerWindow::init()
    {
        refresh();

        const auto loadIfMissing = [this]( Handle<Texture>& icon, const std::string_view iconName )
        {
            if ( Get( icon ) == nullptr )
            {
                icon = getTextureForPath( Paths::g_iconsPath, iconName );
            }
        };

        loadIfMissing( _fileIcon, "file_icon.png" );
        loadIfMissing( _soundIcon, "sound_icon.png" );
        loadIfMissing( _shaderIcon, "shader_icon.png" );

        _geometryIconNames[to_base(GeometryFormat::_3DS)]     = "3ds_icon.png";
        _geometryIconNames[to_base(GeometryFormat::ASE)]      = "ase_icon.png";
        _geometryIconNames[to_base(GeometryFormat::FBX)]      = "fbx_icon.png";
        _geometryIconNames[to_base(GeometryFormat::MD2)]      = "md2_icon.png";
        _geometryIconNames[to_base(GeometryFormat::MD5)]      = "md5_icon.png";
        _geometryIconNames[to_base(GeometryFormat::OBJ)]      = "obj_icon.png";
        _geometryIconNames[to_base(GeometryFormat::DAE)]      = "collada.png";
        _geometryIconNames[to_base(GeometryFormat::GLTF)]     = "gltf.png";
        _geometryIconNames[to_base(GeometryFormat::X)]        = "x_icon.png";
        _geometryIconNames[to_base(GeometryFormat::DVD_ANIM)] = "divide.png";
        _geometryIconNames[to_base(GeometryFormat::DVD_GEOM)] = "divide.png";
        _geometryIconNames[to_base(GeometryFormat::COUNT)]    = "file_icon.png";

        for (U8 i = 0u; i < to_U8(GeometryFormat::COUNT) + 1u; ++i)
        {
            loadIfMissing( _geometryIcons[i], _geometryIconNames[i] );
        }
    }

    void ContentExplorerWindow::refresh()
    {
        const ResourcePath selectedPath = _selectedDir != nullptr ? _selectedDir->_path : Paths::g_assetsLocation;

        _selectedDir = nullptr;
        _dirToExpand = nullptr;
        _clickedFile = nullptr;
        if ( _selectedMesh != nullptr )
        {
            clearPreview();
        }
        _currentDirectories.clear();
        _currentDirectories.resize(2);

        getDirectoryStructureForPath(Paths::g_assetsLocation, _currentDirectories[0]);
        _currentDirectories[0]._name = Paths::g_assetsLocation;
        _currentDirectories[0]._label = _currentDirectories[0]._name.string();

        getDirectoryStructureForPath(Paths::g_xmlDataLocation, _currentDirectories[1]);
        _currentDirectories[1]._name = Paths::g_xmlDataLocation;
        _currentDirectories[1]._label = _currentDirectories[1]._name.string();

        for ( const Directory& dir : _currentDirectories )
        {
            if ( _selectedDir == nullptr )
            {
                _selectedDir = FindDirectory( dir, selectedPath );
            }
        }
        if ( _selectedDir == nullptr )
        {
            _selectedDir = &_currentDirectories[0];
        }

        search();
    }

    void ContentExplorerWindow::search()
    {
        _matchCount = 0u;
        _searchResults.clear();
        if ( _filter.IsActive() )
        {
            for ( const Directory& dir : _currentDirectories )
            {
                searchDirectory( dir );
            }
        }
    }

    void ContentExplorerWindow::searchDirectory( const Directory& dir )
    {
        for ( const File& file : dir._files )
        {
            if ( _filter.PassFilter( file._path.string().c_str() ) )
            {
                ++_matchCount;
                if ( _searchResults.size() < MAX_SEARCH_RESULTS )
                {
                    _searchResults.push_back( { &dir, &file } );
                }
            }
        }

        for ( const Directory_uptr& child : dir._children )
        {
            searchDirectory( *child );
        }
    }

    void ContentExplorerWindow::update([[maybe_unused]] const U64 deltaTimeUS) {

        // One per frame to avoid massive stutters.
        if (!_textureLoadQueue.empty())
        {
            const EditorFileEntry entry = _textureLoadQueue.top();
            _textureLoadQueue.pop();
            _loadedTextures[_ID((entry._path / entry._file._path).string())] = getTextureForPath( entry._path, entry._file._path.string());
        }

        _textureLoadQueueLocked = false;
    }

    void ContentExplorerWindow::clearPreview() noexcept
    {
        _selectedMesh        = nullptr;
        _clearPreviewQueued  = true;
        _requestedPreviewDir = nullptr;
        _previewTexture      = INVALID_HANDLE<Texture>;
        _discardPendingMesh  = _pendingPreviewMesh != INVALID_HANDLE<Mesh>;
        Attorney::EditorGeneralWidget::setPreviewNode( _parent, nullptr );
    }

    void ContentExplorerWindow::frameEnded()
    {
        if ( _clearPreviewQueued )
        {
            if ( _previewMeshNode != nullptr && _previewSceneGraph != nullptr )
            {
                _previewSceneGraph->destroySceneGraphNode( _previewMeshNode );
            }
            _previewMeshNode    = nullptr;
            _previewSceneGraph  = nullptr;
            _clearPreviewQueued = false;
        }

        if ( _pendingPreviewMesh != INVALID_HANDLE<Mesh> )
        {
            if ( _pendingPreviewLoadTasks.load( std::memory_order_acquire ) != 0u )
            {
                return;
            }
            const ResourceState state = ResourceCache::Inspect( _pendingPreviewMesh )._state;
            if ( IsLoading( state ) )
            {
                return;
            }
            if ( state != ResourceState::RES_LOADED || _discardPendingMesh )
            {
                if ( !_discardPendingMesh )
                {
                    Attorney::EditorGeneralWidget::showStatusMessage( _parent,
                                                                      LOCALE_TEXT( "EDITOR_CONTENT_STATUS_LOAD_PREVIEW_FAILED" ),
                                                                      Time::SecondsToMilliseconds<F32>( 3 ),
                                                                      true );
                }
                DestroyResource( _pendingPreviewMesh );
                _discardPendingMesh = false;
            }
        }

        if ( _requestedPreviewDir != nullptr )
        {
            _pendingPreviewMesh = LoadModel( ModelAssetName( _requestedPreviewDir->_path, _selectedMesh->_path.string() ), _pendingPreviewLoadTasks );
            _requestedPreviewDir = nullptr;
            if ( _pendingPreviewMesh == INVALID_HANDLE<Mesh> )
            {
                Attorney::EditorGeneralWidget::showStatusMessage( _parent,
                                                                  LOCALE_TEXT( "EDITOR_CONTENT_STATUS_LOAD_PREVIEW_FAILED" ),
                                                                  Time::SecondsToMilliseconds<F32>( 3 ),
                                                                  true );
            }
            return;
        }
        if ( _pendingPreviewMesh == INVALID_HANDLE<Mesh> )
        {
            return;
        }

        ProjectManager* manager = _parent.context().kernel().projectManager().get();
        Project*        project = manager != nullptr ? manager->activeProject().get() : nullptr;
        Scene*          scene   = project != nullptr ? project->getActiveScene() : nullptr;
        SceneGraph*     graph   = scene != nullptr ? scene->sceneGraph().get() : nullptr;
        if ( graph == nullptr )
        {
            return;
        }

        SceneGraphNodeDescriptor descriptor{};
        descriptor._name          = Get( _pendingPreviewMesh )->resourceName().c_str();
        descriptor._nodeHandle    = FromHandle( _pendingPreviewMesh );
        descriptor._componentMask = to_base( ComponentType::TRANSFORM ) |
                                    to_base( ComponentType::BOUNDS ) |
                                    to_base( ComponentType::RENDERING );
        _previewSceneGraph = graph;
        _previewMeshNode   = graph->createDetachedNode( descriptor );
        if ( _previewMeshNode == nullptr )
        {
            _previewSceneGraph = nullptr;
            DestroyResource( _pendingPreviewMesh );
            return;
        }
        Attorney::EditorGeneralWidget::setPreviewNode( _parent, _previewMeshNode );
        _pendingPreviewMesh = INVALID_HANDLE<Mesh>;
    }

    void ContentExplorerWindow::getDirectoryStructureForPath(const ResourcePath& directoryPath, Directory& directoryOut) const
    {
        vector<DirectoryEntry> entries;
        const FileError listError = listDirectory( directoryPath, false, entries );
        if ( listError == FileError::FILE_NOT_FOUND )
        {
            return;
        }

        if ( listError != FileError::NONE )
        {
            Console::errorfn( LOCALE_STR( "ERROR_EDITOR_CONTENT_EXPLORER_CANNOT_FULLY_LIST" ), directoryPath.string().c_str(), Names::fileError[to_base( listError )] );
        }

        directoryOut._name = getTopLevelFolderName(directoryPath);
        directoryOut._label = directoryOut._name.string();
        directoryOut._path = directoryPath;

        for (const DirectoryEntry& entry : entries)
        {
            const ResourcePath entryPath = directoryPath / entry._path;
            if (entry._type == FileSystemEntryType::FILE)
            {
                if (IsValidFile(entryPath))
                {
                    directoryOut._files.emplace_back(entry._path, getExtension(entry._path).substr(1).c_str());
                }
            }
            else if (entry._type == FileSystemEntryType::DIRECTORY)
            {
                auto& childDirectory = directoryOut._children.emplace_back(std::make_unique<Directory>());
                getDirectoryStructureForPath(entryPath, *childDirectory);
            }
        }
    }

    void ContentExplorerWindow::printDirectoryStructure(const Directory& dir, const bool open)
    {
        ImGuiTreeNodeFlags nodeFlags = ImGuiTreeNodeFlags_OpenOnArrow | ImGuiTreeNodeFlags_OpenOnDoubleClick | ImGuiTreeNodeFlags_SpanAvailWidth;
        if ( open )
        {
            nodeFlags |= ImGuiTreeNodeFlags_DefaultOpen;
        }
        if ( _selectedDir == &dir && !_filter.IsActive() )
        {
            nodeFlags |= ImGuiTreeNodeFlags_Selected;
        }

        if (dir._children.empty()) {
            nodeFlags |= ImGuiTreeNodeFlags_Leaf | ImGuiTreeNodeFlags_NoTreePushOnOpen;
        }

        if ( _dirToExpand == &dir )
        {
            ImGui::SetNextItemOpen( true );
            _dirToExpand = nullptr;
        }

        const bool nodeOpen = ImGui::TreeNodeEx( dir._label.c_str(), nodeFlags );
        if ( ImGui::IsItemClicked() && !ImGui::IsItemToggledOpen() )
        {
            _selectedDir = &dir;
            _filter.Clear();
            search();
        }

        if ( nodeOpen )
        {
            for (const auto& childDirectory : dir._children) {
                printDirectoryStructure(*childDirectory, false);
            }
       
            if (!dir._children.empty()) {
                ImGui::TreePop();
            }
        }
    }

    void ContentExplorerWindow::drawInternal() {
        PROFILE_SCOPE_AUTO(Profiler::Category::GUI);

        const ImGuiContext& imguiContext = Attorney::EditorGeneralWidget::getImGuiContext(_parent, Editor::ImGuiContextType::Editor);

        const auto isSoundFile = [](const char* extension) {
            for (const char* ext : g_soundExtensions) {
                if (Util::CompareIgnoreCase(extension, ext)) {
                    return true;
                }
            }

            return false;
        }; 
        
        const auto isShaderFile = [](const char* extension) {
            for (const char* ext : g_shaderExtensions) {
                if (Util::CompareIgnoreCase(extension, ext)) {
                    return true;
                }
            }

            return false;
        };
        
        const auto openFileInEditor = [&](const ResourcePath& path, const File& file) {
            const ResourcePath& textEditor = Attorney::EditorGeneralWidget::externalTextEditorPath(_parent);

            if (openFile(textEditor.string(), path, file._path.string()) != FileError::NONE)
            {
                Attorney::EditorGeneralWidget::showStatusMessage(_parent, LOCALE_TEXT("EDITOR_CONTENT_STATUS_OPEN_FILE_FAILED"), Time::SecondsToMilliseconds<F32>(3), true);
            }
        };

        constexpr U8 buttonSize = 64u;

        const bool flipImages = !ImageTools::UseUpperLeftOrigin();
        const ImVec2 uv0{ 0.f, flipImages ? 1.f : 0.f };
        const ImVec2 uv1{ 1.f, flipImages ? 0.f : 1.f };

        ImGui::AlignTextToFramePadding();
        ImGui::TextUnformatted( ICON_FK_SEARCH );
        ImGui::SameLine();
        const ImGuiStyle& style = ImGui::GetStyle();
        const F32 refreshWidth = ImGui::CalcTextSize( ICON_FK_REFRESH ).x + 2.f * style.FramePadding.x;
        if ( Util::DrawTextFilter( _filter, "##FindFile", std::max( 1.f, ImGui::GetContentRegionAvail().x - refreshWidth - style.ItemSpacing.x ) ) )
        {
            search();
        }
        if ( ImGui::IsItemHovered() )
        {
            ImGui::SetTooltip( "%s", LOCALE_TEXT( "EDITOR_CONTENT_TOOLTIP_FIND" ) );
        }
        ImGui::SameLine();
        if ( ImGui::Button( ICON_FK_REFRESH "##RefreshFiles" ) )
        {
            refresh();
        }
        if ( ImGui::IsItemHovered() )
        {
            ImGui::SetTooltip( "%s", LOCALE_TEXT( "EDITOR_CONTENT_TOOLTIP_REFRESH" ) );
        }

        ImGui::PushStyleVar(ImGuiStyleVar_ChildRounding, 5.0f);

        {
            ImGui::BeginChild("Folders", ImVec2(ImGui::GetContentRegionAvail().x * 0.3f, -1), true, ImGuiWindowFlags_HorizontalScrollbar);

            for (const Directory& dir : _currentDirectories) {
                printDirectoryStructure(dir, true);
            }

            ImGui::EndChild();
        }
        ImGui::SameLine();
        {
            ImGui::BeginChild("Contents", ImVec2(0, -1), true, ImGuiWindowFlags_HorizontalScrollbar);

            if ( imguiContext.IO.MouseClickedCount[ImGuiMouseButton_Left] == 1u )
            {
                _clickedFile = nullptr;
            }

            const auto isDoubleClick = [this, &imguiContext]( const bool clicked, const File& file )
            {
                // The first click may have been on a folder that was in this place
                const bool sameFile = _clickedFile == &file;
                _clickedFile = clicked ? &file : _clickedFile;
                return clicked && sameFile && ImGui::IsMouseReleased( ImGuiMouseButton_Left ) &&
                       imguiContext.IO.MouseClickedLastCount[ImGuiMouseButton_Left] == 2u;
            };

            if (_selectedDir != nullptr)
            {
                const bool searching = _filter.IsActive();
                const size_t folderCount = searching ? 0u : _selectedDir->_children.size();
                const size_t fileCount = searching ? _searchResults.size() : _selectedDir->_files.size();
                if ( folderCount + fileCount == 0u )
                {
                    ImGui::TextDisabled( "%s", searching ? LOCALE_TEXT( "EDITOR_CONTENT_NO_FILES_FOUND" ) : LOCALE_TEXT( "EDITOR_CONTENT_FOLDER_EMPTY" ) );
                }
                else if ( searching && _matchCount > fileCount )
                {
                    ImGui::TextDisabled( LOCALE_TEXT( "EDITOR_CONTENT_SHOWING_FIRST" ), fileCount, _matchCount );
                }

                const I32 fittingColumns = std::max( 1, to_I32( ImGui::GetContentRegionAvail().x / (ImGui::GetFontSize() * 8.f) ) );
                ImGui::Columns( std::clamp( to_I32( folderCount + fileCount ), 1, fittingColumns ) );
                bool lockTextureQueue = false;

                const Directory* clickedFolder = nullptr;
                for ( size_t i = 0u; i < folderCount; ++i )
                {
                    const Directory& folder = *_selectedDir->_children[i];
                    ImGui::PushID( &folder );
                    ImGui::PushFont( nullptr, buttonSize * 0.5f );
                    const bool clicked = ImGui::Button( ICON_FK_FOLDER, ImVec2( buttonSize, buttonSize ) );
                    ImGui::PopFont();
                    if ( clicked )
                    {
                        clickedFolder = &folder;
                    }
                    ImGui::TextUnformatted( folder._label.c_str() );
                    ImGui::PopID();
                    ImGui::NextColumn();
                }

                size_t imageButtonIndex = 0u;
                for ( size_t i = 0u; i < fileCount; ++i )
                {
                    const Directory& dir = searching ? *_searchResults[i]._directory : *_selectedDir;
                    const File& file = searching ? *_searchResults[i]._file : _selectedDir->_files[i];
                    Handle<Texture> tex = INVALID_HANDLE<Texture>;
                    bool isImage = false;
                    { // Textures
                        for (const char* extension : g_imageExtensions)
                        {
                            if (Util::CompareIgnoreCase(file._extension.c_str(), extension))
                            {
                                isImage = true;
                                const string path = (dir._path / file._path).string();

                                const auto it = _loadedTextures.find(_ID(path));
                                if (it == std::cend(_loadedTextures) || it->second == INVALID_HANDLE<Texture>)
                                {
                                    if (!_textureLoadQueueLocked && ImGui::IsRectVisible( ImVec2( buttonSize, buttonSize ) ))
                                    {
                                        _textureLoadQueue.push(EditorFileEntry(dir._path, file));
                                        lockTextureQueue = true;
                                    }
                                }
                                else if (Get(it->second)->getState() == ResourceState::RES_LOADED)
                                {
                                    tex = it->second;
                                }
                                break;
                            }
                        }
                    }

                    ImGui::PushID( dir._path.fileSystemPath().c_str() );

                    static string s_pathString = "";
                    s_pathString = file._path.string();

                    const GeometryFormat format = tex != INVALID_HANDLE<Texture> ? GeometryFormat::COUNT : GetGeometryFormatForExtension(file._extension.c_str());

                    bool hasTooltip = false;
                    if (tex != INVALID_HANDLE<Texture>)
                    {
                        const U16 w = Get(tex)->width();
                        const U16 h = Get(tex)->height();
                        const F32 aspect = w / to_F32(h);
                    
                        ImGui::PushStyleColor( ImGuiCol_Button, ImGui::GetStyleColorVec4( _previewTexture == tex ? ImGuiCol_HeaderActive : ImGuiCol_Button ) );
                        const bool clicked = ImGui::ImageButton( Util::StringFormat( "{}_{}", Get( tex )->resourceName(), imageButtonIndex++ ).c_str(),
                                                                 to_TexID( tex ),
                                                                 ImVec2( buttonSize, buttonSize / aspect ),
                                                                 uv0,
                                                                 uv1 );
                        ImGui::PopStyleColor();
                        if ( isDoubleClick( clicked, file ) )
                        {
                            _popupTexture = tex;
                        }
                        else if ( clicked )
                        {
                            clearPreview();
                            _previewTexture = tex;
                        }
                        if ( ImGui::IsItemActive() && Util::IsImageFile( file._path ) )
                        {
                            Util::DragImageFile( dir._path / file._path );
                        }
                        hasTooltip = true;
                        if ( ImGui::IsItemHovered() )
                        {
                            ImGui::SetTooltip( LOCALE_TEXT( "EDITOR_CONTENT_TOOLTIP_IMAGE" ), s_pathString.c_str() );
                        }
                    }
                    else if (format != GeometryFormat::COUNT)
                    {
                        const Handle<Texture> icon = _geometryIcons[to_base(format)];
                        const U16 w = Get(icon)->width();
                        const U16 h = Get(icon)->height();
                        const F32 aspect = w / to_F32(h);

                        const ImVec4 bgColour = _selectedMesh == &file ? ImGui::GetStyleColorVec4( ImGuiCol_HeaderActive ) : ImVec4{ 0.f, 0.f, 0.f, 0.f };
                        const bool clicked = ImGui::ImageButton(Util::StringFormat("{}_{}", _geometryIconNames[to_base(format)], imageButtonIndex++).c_str(), to_TexID(icon), ImVec2(buttonSize, buttonSize / aspect), uv0, uv1, bgColour, ImVec4(1, 1, 1, 1));
                        const bool doubleClicked = isDoubleClick( clicked, file );
                        if ( doubleClicked )
                        {
                            addModel( ModelAssetName( dir._path, file._path.string() ) );
                        }
                        else if ( clicked &&
                                  ( _selectedMesh != &file ||
                                    ( previewMeshNode() == nullptr && _requestedPreviewDir == nullptr && _pendingPreviewMesh == INVALID_HANDLE<Mesh> ) ) )
                        {
                            clearPreview();
                            _selectedMesh        = &file;
                            _requestedPreviewDir = &dir;
                        }
                        hasTooltip = true;
                        if (ImGui::IsItemHovered())
                        {
                            const SceneGraphNode* target = Attorney::EditorGeneralWidget::nodeCreator( _parent ).targetParent();
                            ImGui::SetTooltip( LOCALE_TEXT( "EDITOR_CONTENT_TOOLTIP_MESH" ),
                                               target != nullptr && target->parent() != nullptr ? target->name().c_str()
                                                                                                : LOCALE_TEXT( "EDITOR_ADD_NODE_THE_SCENE_ROOT" ) );
                        }
                    }
                    else if (isSoundFile(file._extension.c_str()))
                    {
                        const U16 w = Get(_soundIcon)->width();
                        const U16 h = Get(_soundIcon)->height();
                        const F32 aspect = w / to_F32(h);

                        if (ImGui::ImageButton(Util::StringFormat("{}_{}", Get(_soundIcon)->resourceName(), imageButtonIndex++).c_str(), to_TexID(_soundIcon), ImVec2(buttonSize, buttonSize / aspect), uv0, uv1))
                        {
                            //ToDo: Play sound file -Ionut
                        }
                    } else if (isShaderFile(file._extension.c_str())) {
                        const U16 w = Get(_shaderIcon)->width();
                        const U16 h = Get(_shaderIcon)->height();
                        const F32 aspect = w / to_F32(h);

                        if (ImGui::ImageButton(Util::StringFormat("{}_{}", Get(_shaderIcon)->resourceName(), imageButtonIndex++).c_str(), to_TexID(_shaderIcon), ImVec2(buttonSize, buttonSize / aspect), uv0, uv1))
                        {
                            openFileInEditor(dir._path, file);
                        }
                    }
                    else
                    {
                        const U16 w = Get(_fileIcon)->width();
                        const U16 h = Get(_fileIcon)->height();
                        const F32 aspect = w / to_F32(h);

                        if (ImGui::ImageButton(Util::StringFormat("{}_{}", Get(_fileIcon)->resourceName(), imageButtonIndex++).c_str(), to_TexID(_fileIcon), ImVec2(buttonSize, buttonSize / aspect), uv0, uv1) && !isImage)
                        {
                            openFileInEditor( dir._path, file);
                        }
                    }

                    if ( ( _selectedMesh != nullptr || _previewTexture != INVALID_HANDLE<Texture> ) &&
                         !isImage && format == GeometryFormat::COUNT && ImGui::IsItemClicked() )
                    {
                        clearPreview();
                    }

                    if (!hasTooltip && ImGui::IsItemHovered())
                    {
                        ImGui::SetTooltip( "%s", s_pathString.c_str() );
                    }

                    ImGui::TextUnformatted( s_pathString.c_str() );
                    if ( searching && ImGui::IsItemHovered() )
                    {
                        ImGui::SetTooltip( "%s", dir._path.string().c_str() );
                    }

                    ImGui::PopID();
                    ImGui::NextColumn();
                    if (lockTextureQueue)
                    {
                        _textureLoadQueueLocked = true;
                    }
                }

                if ( clickedFolder != nullptr )
                {
                    _clickedFile = nullptr;
                    _dirToExpand = _selectedDir;
                    _selectedDir = clickedFolder;
                }
            }
            ImGui::EndChild();
        }

        const bool closed = Attorney::EditorGeneralWidget::modalTextureView( _parent,                                        //editor
                                                                             LOCALE_TEXT( "EDITOR_CONTENT_IMAGE_PREVIEW" ), //modalName
                                                                             _popupTexture,                                  //tex
                                                                             float2( 512, 512 ),                             //dimensions
                                                                             true,                                           //preserveAspect
                                                                             true );                                         //useModal
        if ( closed )
        {
            _popupTexture = INVALID_HANDLE<Texture>;
        }

        ImGui::PopStyleVar();
    }

    Handle<Texture> ContentExplorerWindow::getTextureForPath(const ResourcePath& texturePath, const std::string_view textureName) const
    {
        ResourceDescriptor<Texture> textureResource(textureName);
        textureResource.assetName( textureName );
        textureResource.assetLocation(texturePath);

        return CreateResource(textureResource);
    }

    string ContentExplorerWindow::ModelAssetName( const ResourcePath& modelPath, const std::string_view modelName )
    {
        string relativeName = ( modelPath / modelName ).getRelative( Paths::g_modelsLocation ).string();
        std::replace( relativeName.begin(), relativeName.end(), '\\', '/' );
        return relativeName;
    }

    Handle<Mesh> ContentExplorerWindow::LoadModel( const string& assetName, std::atomic_uint& taskCounter )
    {
        ResourceDescriptor<Mesh> model = XMLModelDescriptor<Mesh>( assetName );
        model.waitForReady( false );

        return CreateResource( model, taskCounter );
    }

    void ContentExplorerWindow::addModel( const string& assetName ) const
    {
        NodeCreator& creator = Attorney::EditorGeneralWidget::nodeCreator( _parent );
        const SceneGraphNode* target = creator.targetParent();
        const char* blockedReason = nullptr;
        if ( target == nullptr )
        {
            blockedReason = "No scene is open";
        }
        else if ( assetName.empty() || assetName.starts_with( "../" ) )
        {
            blockedReason = "Models must be in Assets/Models to be added to a scene";
        }
        else
        {
            blockedReason = NodeKindBlockedReason( NodeKind::MODEL, creator.addContext( *target ) );
        }

        if ( blockedReason != nullptr )
        {
            Attorney::EditorGeneralWidget::showStatusMessage( _parent, blockedReason, Time::SecondsToMilliseconds<F32>( 3 ), true );
            return;
        }
        creator.addModel( assetName, target->getGUID() );
    }
} //namespace Divide
