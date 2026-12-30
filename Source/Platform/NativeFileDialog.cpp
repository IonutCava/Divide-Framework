// Copyright (c) 2026 DIVIDE-Studio

#include "Headers/NativeFileDialog.h"
#include "Headers/PlatformRuntime.h"

#include "Utility/Headers/Localization.h"

#include <SDL3/SDL_dialog.h>
#include <SDL3/SDL_error.h>
#include <SDL3/SDL_properties.h>

namespace Divide
{
    struct NativeFileDialog::State
    {
        struct OwnedFilter
        {
            string _name;
            string _extensions;
        };

        vector<OwnedFilter> _ownedFilters;
        vector<SDL_DialogFileFilter> _filters;
        ResourcePath _selection;
        string _error;
        bool _failed = false;
        std::atomic_bool _closed = false;

        /// SDL may call this from another thread, and after the dialog object is gone.
        static void SDLCALL OnClose( void* userData, const char* const* files, [[maybe_unused]] const int filter )
        {
            const std::unique_ptr<std::shared_ptr<State>> owner{ static_cast<std::shared_ptr<State>*>( userData ) };
            State& state = **owner;
            if ( files == nullptr )
            {
                state._failed = true;
                const char* err = SDL_GetError();
                state._error = err != nullptr ? err : "";
            }
            else if ( *files != nullptr )
            {
                state._selection = ResourcePath{ *files };
            }
            state._closed.store( true, std::memory_order_release );
        }
    };

    void NativeFileDialog::open( SDL_Window* parent, const char* title, const ResourcePath& startLocation, const std::span<const FileDialogFilter> filters )
    {
        DIVIDE_ASSERT( Runtime::isMainThread() && !isOpen() );

        _state = std::make_shared<State>();
        _state->_ownedFilters.reserve( filters.size() );
        _state->_filters.reserve( filters.size() );
        for ( const FileDialogFilter& filter : filters )
        {
            State::OwnedFilter& owned = _state->_ownedFilters.emplace_back( State::OwnedFilter
            {
                ._name       = filter._name != nullptr ? filter._name : "",
                ._extensions = filter._extensions != nullptr ? filter._extensions : ""
            } );
            _state->_filters.push_back( SDL_DialogFileFilter
            {
                .name    = owned._name.c_str(),
                .pattern = owned._extensions.c_str()
            } );
        }

        const SDL_PropertiesID properties = SDL_CreateProperties();
        SDL_SetPointerProperty( properties, SDL_PROP_FILE_DIALOG_WINDOW_POINTER, parent );
        SDL_SetStringProperty( properties, SDL_PROP_FILE_DIALOG_TITLE_STRING, title );
        if ( !startLocation.empty() )
        {
            std::filesystem::path location = startLocation.fileSystemPath();
            SDL_SetStringProperty( properties, SDL_PROP_FILE_DIALOG_LOCATION_STRING, location.make_preferred().string().c_str() );
        }
        if ( !filters.empty() )
        {
            SDL_SetPointerProperty( properties, SDL_PROP_FILE_DIALOG_FILTERS_POINTER, _state->_filters.data() );
            SDL_SetNumberProperty( properties, SDL_PROP_FILE_DIALOG_NFILTERS_NUMBER, to_I32( filters.size() ) );
        }
        SDL_ShowFileDialogWithProperties( SDL_FILEDIALOG_OPENFILE, State::OnClose, new std::shared_ptr<State>( _state ), properties );
        SDL_DestroyProperties( properties );
    }

    bool NativeFileDialog::isOpen() const noexcept
    {
        return _state != nullptr && !_state->_closed.load( std::memory_order_acquire );
    }

    ResourcePath NativeFileDialog::takeSelection()
    {
        return _state != nullptr && !isOpen() ? std::exchange( _state->_selection, {} ) : ResourcePath{};
    }

    bool NativeFileDialog::takeFailure()
    {
        if ( _state != nullptr && !isOpen() && std::exchange( _state->_failed, false ) )
        {
            const string error = std::exchange( _state->_error, {} );
            Console::errorfn( LOCALE_STR( "ERROR_FILE_DIALOG_SYSTEM_S_FILE_DIALOG_FAILED" ), error );
            return true;
        }
        return false;
    }
} //namespace Divide
