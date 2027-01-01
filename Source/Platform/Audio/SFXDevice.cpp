

#include "Headers/SFXDevice.h"

#include "Platform/Audio/fmod/Headers/FmodWrapper.h"
#include "Platform/Audio/sdl_mixer/Headers/SDLWrapper.h"
#include "Platform/Audio/openAl/Headers/ALWrapper.h"

#include "Core/Headers/Configuration.h"
#include "Core/Headers/PlatformContext.h"
#include "Utility/Headers/Localization.h"

namespace Divide {

SFXDevice::SFXDevice(PlatformContext& context)
    : AudioAPIWrapper("SFXDevice", context),
      _state(true, true, true, true),
      _api(nullptr)
{
}

SFXDevice::~SFXDevice()
{
    closeAudioAPI();
}

ErrorCode SFXDevice::initAudioAPI() {
    DIVIDE_ASSERT(_api == nullptr, "SFXDevice error: initAudioAPI called twice!");

    switch (_apiID)
    {
        case AudioAPI::FMOD: {
            _api = std::make_unique<FMOD_API>(_context );
        } break;
        case AudioAPI::OpenAL: {
            _api = std::make_unique<OpenAL_API>( _context );
        } break;
        case AudioAPI::SDL: {
            _api = std::make_unique<SDL_API>( _context, *this );
        } break;
        default:
        case AudioAPI::COUNT:
        {
            Console::errorfn(LOCALE_STR("ERROR_SFX_DEVICE_API"));
            return ErrorCode::SFX_NON_SPECIFIED;
        }
    }

    return _api->initAudioAPI();
}

void SFXDevice::closeAudioAPI() {
    _musicPlaylists.clear();
    _currentPlaylist.second.clear();
    _musicPlaybackGate.cancelPending();
    _musicPlaybackGate.setReady( true );
    _pendingMusic = INVALID_HANDLE<AudioDescriptor>;
    _pendingDirectMusic = false;
    _simulationPaused = false;
    _musicPaused = false;

    if (_api != nullptr) {
        _api->closeAudioAPI();
        _api.reset();
    }
}

void SFXDevice::idle() {
    NOP();
}

bool SFXDevice::frameStarted( [[maybe_unused]] const FrameEvent& evt )
{
    PROFILE_SCOPE_AUTO( Divide::Profiler::Category::Sound );

    if ( _musicPlaybackGate.consumePendingPlayback() )
    {
        DIVIDE_ASSERT( _api != nullptr, "SFXDevice error: pending music playback requires an initialized audio API!" );
        if ( _pendingDirectMusic )
        {
            _api->playPreloadedMusic( _pendingMusic );
        }
        else if ( !_currentPlaylist.second.empty() )
        {
            _api->playPreloadedMusic( _currentPlaylist.second[_currentPlaylist.first] );
        }

        _pendingMusic = INVALID_HANDLE<AudioDescriptor>;
        _pendingDirectMusic = false;
    }

    if (_musicAdvance.consumeAdvance()) {
        if (!_currentPlaylist.second.empty())
        {
            _currentPlaylist.first = (_currentPlaylist.first + 1u) % _currentPlaylist.second.size();
            _api->playMusic(_currentPlaylist.second[_currentPlaylist.first]);
        }
        else
        {
            _api->stopMusic();
        }
    }

    return true;
}

bool SFXDevice::playSound(const Handle<AudioDescriptor> sound) {
    PROFILE_SCOPE_AUTO( Divide::Profiler::Category::Sound );

    DIVIDE_ASSERT(_api != nullptr, "SFXDevice error: playSound called without init!");

    return !_simulationPaused && _api->playSound(sound);
}

void SFXDevice::updateSound(const Handle<AudioDescriptor> sound) {
    if (_api != nullptr)
    {
        _api->updateSound(sound);
    }
}

void SFXDevice::advanceOfflineMix( const U64 durationUS )
{
    if ( _api != nullptr )
    {
        _api->advanceOfflineMix( durationUS );
    }
}

void SFXDevice::releaseSound(const Handle<AudioDescriptor> sound) {
    if (_api != nullptr)
    {
        _api->releaseSound(sound);
    }
}

void SFXDevice::setListener(const mat4<F32>& viewMatrix) {
    if (_api != nullptr)
    {
        _api->setListener(viewMatrix);
    }
}

bool SFXDevice::preloadSound(const Handle<AudioDescriptor> sound) {
    DIVIDE_ASSERT(_api != nullptr, "SFXDevice error: preloadSound called without init!");

    return _api->preloadSound(sound);
}

void SFXDevice::addMusic(const U32 playlistEntry, const Handle<AudioDescriptor> music) {
    auto& [crtPlaylistIndex, songs] = _musicPlaylists[playlistEntry];
    songs.push_back(music);
    crtPlaylistIndex = 0;
}

void SFXDevice::removeMusic(const Handle<AudioDescriptor> music) {
    if ( _pendingDirectMusic && _pendingMusic == music )
    {
        _musicPlaybackGate.cancelPending();
        _pendingMusic = INVALID_HANDLE<AudioDescriptor>;
        _pendingDirectMusic = false;
    }

    const auto removeFrom = [music](MusicPlaylist& playlist) -> bool
    {
        auto& [crtPlaylistIndex, songs] = playlist;
        const size_t previousSize = songs.size();
        songs.erase(eastl::remove(begin(songs), end(songs), music), end(songs));
        if (crtPlaylistIndex >= songs.size())
        {
            crtPlaylistIndex = 0u;
        }
        return songs.size() != previousSize;
    };

    for (auto& entry : _musicPlaylists)
    {
        removeFrom(entry.second);
    }

    if (removeFrom(_currentPlaylist))
    {
        // The current track may be the one being released, so never let the backend touch it again
        if (_api != nullptr)
        {
            _api->stopMusic();
        }
        _currentPlaylist = MusicPlaylist();
    }

    if (_api != nullptr)
    {
        _api->releaseMusic(music);
    }
}

size_t SFXDevice::musicTrackCount(const U32 playlistEntry) const {
    const MusicPlaylists::const_iterator it = _musicPlaylists.find(playlistEntry);
    return it != std::cend(_musicPlaylists) ? it->second.second.size() : 0u;
}

bool SFXDevice::playMusic(const U32 playlistEntry) {
    const MusicPlaylists::iterator it = _musicPlaylists.find(playlistEntry);
    if (it != std::cend(_musicPlaylists)) {
        return playMusic(it->second);
    }

    return false;
}

bool SFXDevice::musicEnabled() const noexcept
{
    return _context.config().audio.enableMusic;
}

void SFXDevice::setMusicEnabled( const bool enabled )
{
    Configuration& config = _context.config();
    if ( config.audio.enableMusic == enabled )
    {
        return;
    }

    config.audio.enableMusic = enabled;
    config.changed( true );

    if ( enabled )
    {
        auto ret = playMusic( 0u );
        DIVIDE_UNUSED( ret );
    }
    else
    {
        stopMusic();
    }
}

bool SFXDevice::playMusic(const MusicPlaylist& playlist) {
    PROFILE_SCOPE_AUTO( Divide::Profiler::Category::Sound );

    if (!playlist.second.empty() && musicEnabled()) {
        _currentPlaylist = playlist;
        _pendingMusic = INVALID_HANDLE<AudioDescriptor>;
        _pendingDirectMusic = false;
        if ( _musicPlaybackGate.requestPlayback() )
        {
            _api->playMusic(_currentPlaylist.second[_currentPlaylist.first]);
        }
        else
        {
            _api->preloadMusic( _currentPlaylist.second[_currentPlaylist.first] );
        }
        return true;
    }

    return false;
}

void SFXDevice::playMusic(const Handle<AudioDescriptor> music) {
    PROFILE_SCOPE_AUTO( Divide::Profiler::Category::Sound );

    if ( music != INVALID_HANDLE<AudioDescriptor> && !musicEnabled() )
    {
        return;
    }

    if ( music == INVALID_HANDLE<AudioDescriptor> || _musicPlaybackGate.requestPlayback() )
    {
        _pendingDirectMusic = false;
        _api->playMusic(music);
    }
    else
    {
        _api->preloadMusic( music );
        _pendingMusic = music;
        _pendingDirectMusic = true;
    }
}

void SFXDevice::setMusicPlaybackReady( const bool ready )
{
    _musicPlaybackGate.setReady( ready );
}

void SFXDevice::setSimulationPaused( const bool paused )
{
    if (_simulationPaused == paused)
    {
        return;
    }

    _simulationPaused = paused;
    if (paused)
    {
        _api->pauseMusic();
        _api->pauseAllSounds();
    }
    else
    {
        _api->resumeAllSounds();
        if (!_musicPaused)
        {
            _api->resumeMusic();
        }
    }
}

void SFXDevice::pauseMusic() {
    DIVIDE_ASSERT(_api != nullptr, "SFXDevice error: pauseMusic called without init!");

    _musicPaused = true;
    _api->pauseMusic();
}

void SFXDevice::resumeMusic() {
    DIVIDE_ASSERT(_api != nullptr, "SFXDevice error: resumeMusic called without init!");

    _musicPaused = false;
    if (!_simulationPaused)
    {
        _api->resumeMusic();
    }
}

void SFXDevice::stopMusic() {
    DIVIDE_ASSERT(_api != nullptr, "SFXDevice error: stopMusic called without init!");

    _musicPlaybackGate.cancelPending();
    _pendingMusic = INVALID_HANDLE<AudioDescriptor>;
    _pendingDirectMusic = false;
    _api->stopMusic();
}

void SFXDevice::pauseAllSounds() {
    DIVIDE_ASSERT(_api != nullptr, "SFXDevice error: pauseAllSounds called without init!");

    _api->pauseAllSounds();
}

void SFXDevice::resumeAllSounds() {
    DIVIDE_ASSERT(_api != nullptr, "SFXDevice error: resumeAllSounds called without init!");

    _api->resumeAllSounds();
}

void SFXDevice::stopAllSounds() {
    DIVIDE_ASSERT(_api != nullptr, "SFXDevice error: stopAllSounds called without init!");

    _api->stopAllSounds();
}

void SFXDevice::setMusicVolume(const I8 value) {
    DIVIDE_ASSERT(_api != nullptr, "SFXDevice error: setMusicVolume called without init!");

    _api->setMusicVolume(value);
}

void SFXDevice::setSoundVolume(const I8 value) {
    DIVIDE_ASSERT(_api != nullptr, "SFXDevice error: setSoundVolume called without init!");

    _api->setSoundVolume(value);
}

void SFXDevice::trackFinished(const TrackDetails& details) noexcept
{
    if (details._isMusic)
    {
        _musicAdvance.onMusicFinished();
    }
}

void SFXDevice::dumpPlaylists() {
    _currentPlaylist = MusicPlaylist();
    _musicPlaylists.clear();
    _musicPlaybackGate.cancelPending();
    _pendingMusic = INVALID_HANDLE<AudioDescriptor>;
    _pendingDirectMusic = false;
}

}; //namespace Divide
