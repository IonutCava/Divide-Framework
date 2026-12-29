// Copyright (c) 2026 DIVIDE-Studio

#include "Headers/NativeFileDialog.h"
#include "Headers/PlatformRuntime.h"

#include <SDL3/SDL_dialog.h>
#include <SDL3/SDL_error.h>
#include <SDL3/SDL_properties.h>
#include "Utility/Headers/Localization.h"

namespace Divide
{
    struct NativeFileDialog::State
    {
        vector<SDL_DialogFileFilter> _filters;
        ResourcePath _selection;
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
                Console::errorfn( LOCALE_STR( "ERROR_FILE_DIALOG_SYSTEM_S_FILE_DIALOG_FAILED" ), SDL_GetError() );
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
        for ( const FileDialogFilter& filter : filters )
        {
            _state->_filters.push_back( SDL_DialogFileFilter{ .name = filter._name, .pattern = filter._extensions } );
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
        return _state != nullptr && !isOpen() && std::exchange( _state->_failed, false );
    }
} //namespace Divide
