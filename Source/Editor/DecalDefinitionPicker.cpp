// Copyright (c) 2026 DIVIDE-Studio

#include "Headers/DecalDefinitionPicker.h"

#include "ECS/Components/Headers/DecalComponent.h"
#include "Platform/File/Headers/FileManagement.h"
#include "Rendering/Decals/Headers/DecalDefinitionAsset.h"
#include "Utility/Headers/Localization.h"

namespace Divide
{
    namespace
    {
        constexpr const char* PICKER_FIELD_NAME = "Pick definition";
        constexpr const char* RESCAN_FIELD_NAME = "Rescan definitions";
    }

    void DecalDefinitionPicker::setFiles( const std::span<const ResourcePath> files )
    {
        _names.clear();
        for ( const ResourcePath& file : files )
        {
            const std::filesystem::path& path = file.fileSystemPath();
            if ( path.extension() == ".xml" )
            {
                const std::string stem = path.stem().string();
                if ( Decals::IsDecalAssetName( stem ) )
                {
                    _names.emplace_back( stem.c_str(), stem.size() );
                }
            }
        }

        eastl::sort( _names.begin(), _names.end() );
        _names.erase( eastl::unique( _names.begin(), _names.end() ), _names.end() );
        _componentsGeneration = U64_MAX;
        _rescanRequested      = false;
    }

    void DecalDefinitionPicker::rescan()
    {
        PROFILE_SCOPE_AUTO( Profiler::Category::Streaming );

        _files.clear();
        if ( !getFilesInDirectory( Paths::g_decalsLocation, _files ) )
        {
            _files.clear();
        }
        setFiles( _files );
    }

    void DecalDefinitionPicker::sync( const std::span<DecalComponent* const> components,
                                      const U64 generation )
    {
        if ( _rescanRequested )
        {
            rescan();
        }
        if ( generation != _componentsGeneration )
        {
            _componentsGeneration = generation;
            for ( DecalComponent* const component : components )
            {
                bind( *component );
            }
        }
    }

    U32 DecalDefinitionPicker::indexOf( const std::string_view name ) const noexcept
    {
        for ( size_t i = 0u; i < _names.size(); ++i )
        {
            if ( std::string_view{ _names[i] } == name )
            {
                return to_U32( i );
            }
        }
        return to_U32( _names.size() );
    }

    void DecalDefinitionPicker::bind( DecalComponent& componentInOut )
    {
        EditorComponent& editor = componentInOut.editorComponent();
        for ( EditorComponentField& field : editor.fields() )
        {
            if ( field._name == PICKER_FIELD_NAME )
            {
                field._range = { 0.f, to_F32( _names.size() ) };
                return;
            }
        }

        EditorComponentField picker = {};
        picker._name                = PICKER_FIELD_NAME;
        picker._tooltip             = LOCALE_TEXT( "EDITOR_PROP_DECAL_PICK_TIP" );
        picker._type                = EditorComponentFieldType::DROPDOWN_TYPE;
        picker._basicType           = PushConstantType::UINT;
        picker._range               = { 0.f, to_F32( _names.size() ) };
        picker._serialise           = false;
        picker._dataGetter          = [this, &componentInOut]( void* const dataOut, void* ) noexcept
        {
            *static_cast<U32*>( dataOut ) = indexOf( componentInOut.settings().definitionName() );
        };
        picker._dataSetter = [this, &componentInOut]( const void* const data, void* )
        {
            const U32 index = *static_cast<const U32*>( data );
            if ( index < _names.size() )
            {
                componentInOut.definitionName( _names[index] );
            }
        };
        // A rescan can reorder entries, and a typed name may have no entry.
        picker._undoDataSetterFactory = [this, &componentInOut]( const void* const oldData,
                                                                 const void* const newData ) -> EditorComponentField::UndoSetter
        {
            const U32     oldIndex = *static_cast<const U32*>( oldData );
            const U32     newIndex = *static_cast<const U32*>( newData );
            const Str<64> oldName  = componentInOut.settings().definitionName();
            const Str<64> newName  = newIndex < _names.size() ? _names[newIndex] : oldName;
            return [&componentInOut, oldIndex, oldName, newName]( const void* const data )
            {
                const Str<64>& name = *static_cast<const U32*>( data ) == oldIndex ? oldName : newName;
                componentInOut.definitionName( name );
            };
        };
        picker._displayNameGetter = [this]( const U32 index, void* ) noexcept
        {
            return index < _names.size() ? _names[index].c_str() : LOCALE_TEXT( "EDITOR_PROP_DECAL_NOT_LISTED" );
        };
        editor.registerField( MOV( picker ) );

        EditorComponentField button = {};
        button._name                = RESCAN_FIELD_NAME;
        button._tooltip             = LOCALE_TEXT( "EDITOR_PROP_DECAL_RESCAN_TIP" );
        button._type                = EditorComponentFieldType::BUTTON;
        button._serialise           = false;
        button._buttonEditsScene    = false;
        editor.registerField( MOV( button ) );

        editor.onChangedCbk( [this]( const std::string_view field ) noexcept
        {
            if ( field == RESCAN_FIELD_NAME )
            {
                _rescanRequested = true;
            }
        } );
    }
} // namespace Divide
