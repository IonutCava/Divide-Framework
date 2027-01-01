// Copyright (c) 2026 DIVIDE-Studio

#include "Headers/SceneSounds.h"

#include "Core/Headers/Console.h"
#include "Core/Headers/LoopTimingData.h"
#include "Core/Resources/Headers/ResourceCache.h"
#include "Platform/Audio/Headers/AudioDescriptor.h"
#include "Platform/Audio/Headers/SFXDevice.h"
#include "Platform/File/Headers/FileManagement.h"
#include "Utility/Headers/Localization.h"

namespace Divide {

namespace
{
    [[nodiscard]] bool ValidInput( const float3* worldPosition, const F32 volume ) noexcept
    {
        return std::isfinite( volume ) &&
               ( worldPosition == nullptr ||
                 ( std::isfinite( worldPosition->x ) && std::isfinite( worldPosition->y ) && std::isfinite( worldPosition->z ) ) );
    }

    void Apply( const Handle<AudioDescriptor> handle, const float3* worldPosition, const F32 volume )
    {
        ResourcePtr<AudioDescriptor> descriptor = Get( handle );
        descriptor->volume( to_U8( std::round( CLAMPED_01( volume ) * 100.f ) ) );
        descriptor->is3D( worldPosition != nullptr );
        descriptor->position( worldPosition != nullptr ? *worldPosition : VECTOR3_ZERO );
    }
}

SceneSounds::SceneSounds( SFXDevice& sfx )
    : _sfx( sfx )
{
}

SceneSounds::~SceneSounds()
{
    for ( Voice& entry : _voices )
    {
        release( entry._handle );
    }
}

void SceneSounds::release( Handle<AudioDescriptor>& handle )
{
    _sfx.releaseSound( handle );
    DestroyResource( handle );
}

void SceneSounds::onTick()
{
    for ( Voice& entry : _voices )
    {
        if ( !entry._pending )
        {
            continue;
        }
        if ( entry._retryTicks > 0u )
        {
            --entry._retryTicks;
            continue;
        }

        // The device refuses while sound is paused or every channel is busy
        entry._playing = _sfx.playSound( entry._handle );
        entry._pending = !entry._playing;
        entry._retryTicks = entry._pending ? to_U32( TICKS_PER_SECOND ) : 0u;
    }
}

SceneSounds::Voice* SceneSounds::voice( const std::string_view name, const Use use )
{
    if ( name.empty() )
    {
        return nullptr;
    }

    const U64 key = _ID( name );
    for ( Voice& entry : _voices )
    {
        if ( entry._key == key && entry._use == use )
        {
            return &entry;
        }
    }
    if ( eastl::find( _failedKeys.cbegin(), _failedKeys.cend(), key ) != _failedKeys.cend() )
    {
        return nullptr;
    }

    const string fileName( name.data(), name.size() );
    const bool found = isPlainRelativePath( name ) && fileExists( Paths::g_soundsLocation, fileName );
    const Handle<AudioDescriptor> handle = found ? load( fileName, use ) : INVALID_HANDLE<AudioDescriptor>;
    if ( handle != INVALID_HANDLE<AudioDescriptor> )
    {
        return &_voices.emplace_back( Voice{ ._key = key, ._handle = handle, ._use = use } );
    }

    if ( _failedKeys.size() < Config::Scripting::MAX_FAILED_SOUNDS )
    {
        _failedKeys.push_back( key );
        if ( !found )
        {
            Console::errorfn( LOCALE_STR( "ERROR_SCRIPT_SOUND_NOT_FOUND" ), fileName );
        }
        if ( _failedKeys.size() == Config::Scripting::MAX_FAILED_SOUNDS )
        {
            Console::errorfn( LOCALE_STR( "ERROR_SCRIPT_SOUND_ERRORS_SUPPRESSED" ) );
        }
    }
    return nullptr;
}

Handle<AudioDescriptor> SceneSounds::load( const string& name, const Use use )
{
    // Two scenes can use one file at the same time, and each needs its own voice
    static std::atomic<U32> s_voiceCount{ 0u };
    ResourceDescriptor<AudioDescriptor> descriptor( Util::StringFormat( "SceneSound_{}_{}", s_voiceCount.fetch_add( 1u ), name ).c_str() );
    descriptor.assetName( name.c_str() );
    descriptor.assetLocation( Paths::g_soundsLocation );
    descriptor.waitForReady( true );
    Handle<AudioDescriptor> handle = CreateResource( descriptor );
    if ( handle != INVALID_HANDLE<AudioDescriptor> )
    {
        Get( handle )->isLooping( use == Use::LOOP );
        if ( !_sfx.preloadSound( handle ) )
        {
            release( handle );
        }
    }
    return handle;
}

void SceneSounds::preload( const std::string_view name )
{
    const Voice* entry = voice( name, Use::ONE_SHOT );
    DIVIDE_UNUSED( entry );
}

bool SceneSounds::play( const std::string_view name, const float3* worldPosition, const F32 volume )
{
    const Voice* entry = ValidInput( worldPosition, volume ) ? voice( name, Use::ONE_SHOT ) : nullptr;
    if ( entry == nullptr )
    {
        return false;
    }
    Apply( entry->_handle, worldPosition, volume );
    return _sfx.playSound( entry->_handle );
}

void SceneSounds::loop( const std::string_view name, const float3* worldPosition, const F32 volume )
{
    Voice* entry = ValidInput( worldPosition, volume ) ? voice( name, Use::LOOP ) : nullptr;
    if ( entry == nullptr )
    {
        return;
    }

    const bool wasPositional = Get( entry->_handle )->is3D();
    Apply( entry->_handle, worldPosition, volume );
    if ( entry->_playing && wasPositional == (worldPosition != nullptr) )
    {
        _sfx.updateSound( entry->_handle );
    }
    else
    {
        entry->_playing = false;
        entry->_pending = true;
    }
}

void SceneSounds::stopLoop( const std::string_view name )
{
    const U64 key = _ID( name );
    for ( auto it = _voices.begin(); it != _voices.end(); ++it )
    {
        if ( it->_key == key && it->_use == Use::LOOP )
        {
            release( it->_handle );
            _voices.erase( it );
            return;
        }
    }
}

} //namespace Divide
