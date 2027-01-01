

#include "Headers/SDLWrapper.h"

#include "Core/Headers/PlatformContext.h"
#include "Core/Headers/RenderSmokeTest.h"
#include "Core/Resources/Headers/ResourceCache.h"
#include "Platform/Audio/Headers/OfflineAudio.h"
#include "Platform/Audio/Headers/SFXDevice.h"
#include "Platform/File/Headers/FileManagement.h"
#include "Utility/Headers/Localization.h"

namespace Divide {

// Equal-power mapping: preserves perceived loudness at center
inline std::pair<F32, F32> panToStereoEqualPower(F32 pan) noexcept
{
    pan = std::max(-1.f, std::min(1.f, pan));
    const F32 angle = (pan + 1.f) * M_PI_DIV_4; // 0..pi/2
    F32 left = std::cos(angle);  // pan=-1 -> cos(0)=1, pan=0 -> cos(pi/4)=0.707, pan=1 -> cos(pi/2)=0
    F32 right = std::sin(angle); // pan=-1 -> 0, pan=0 -> 0.707, pan=1 -> 1
    return {CLAMPED_01(left), CLAMPED_01(right)};
}

template<typename Func, typename... Args>
FORCE_INLINE void SDL_CHECKED(Func&& func, Args&&... args)
{
    if (!func(std::forward<Args>(args)...))
    {
        Console::errorfn("{}", SDL_GetError());
    }
}

constexpr SDL_AudioSpec OFFLINE_SPEC{ SDL_AUDIO_F32, 2, 48000 };

static MIX_Audio* load_audio(MIX_Mixer* mixer, const char* path, const bool predecode, const bool reportErrors)
{
    const auto reportError = [reportErrors](const char* file, const char* error)
    {
        if (reportErrors)
        {
            Console::errorfn(LOCALE_STR("ERROR_SDL_LOAD_SOUND"), file, error);
        }
    };

    MIX_Audio* m = nullptr;
    const char* extension = SDL_strrchr(path, '.');
    if (extension != nullptr && (SDL_strcasecmp(extension, ".mid") == 0 || SDL_strcasecmp(extension, ".midi") == 0))
    {
        const char* soundFontPath = SDL_getenv("DIVIDE_MIDI_SOUNDFONT");
        if (soundFontPath == nullptr || soundFontPath[0] == '\0')
        {
            if (reportErrors)
            {
                Console::errorfn(LOCALE_STR( "ERROR_SFX_MIDI_PLAYBACK_REQUIRES_DIVIDE_MIDI_SOUNDFONT" ), path);
            }
            return nullptr;
        }

        SDL_IOStream* soundFont = SDL_IOFromFile(soundFontPath, "rb");
        if (soundFont == nullptr)
        {
            reportError(soundFontPath, SDL_GetError());
            return nullptr;
        }
        SCOPE_EXIT { SDL_CloseIO(soundFont); };

        SDL_IOStream* audio = SDL_IOFromFile(path, "rb");
        if (audio == nullptr)
        {
            reportError(path, SDL_GetError());
            return nullptr;
        }
        SCOPE_EXIT { SDL_CloseIO(audio); };

        const SDL_PropertiesID properties = SDL_CreateProperties();
        if (properties == 0)
        {
            reportError(path, SDL_GetError());
            return nullptr;
        }
        SCOPE_EXIT { SDL_DestroyProperties(properties); };

        // SDL_mixer 3.2 exposes decoder-specific properties by string, not public macros.
        if (!SDL_SetPointerProperty(properties, "SDL_mixer.decoder.fluidsynth.soundfont_iostream", soundFont) ||
            !SDL_SetPointerProperty(properties, MIX_PROP_AUDIO_LOAD_IOSTREAM_POINTER, audio) ||
            !SDL_SetPointerProperty(properties, MIX_PROP_AUDIO_LOAD_PREFERRED_MIXER_POINTER, mixer) ||
            !SDL_SetBooleanProperty(properties, MIX_PROP_AUDIO_LOAD_PREDECODE_BOOLEAN, predecode))
        {
            reportError(path, SDL_GetError());
            return nullptr;
        }
        m = MIX_LoadAudioWithProperties(properties);
    }
    else
    {
        m = MIX_LoadAudio(mixer, path, predecode);
    }
    if (m == nullptr)
    {
        reportError(path, SDL_GetError());
    }

    return m;
}

SDL_API::SDL_API( PlatformContext& context, SFXDevice& owner )
    : AudioAPIWrapper("SDL", context)
    , _owner( owner )
{
    _activeSoundChannels.fill(nullptr);
}

ErrorCode SDL_API::initAudioAPI()
{
    if (MIX_Init())
    {
        // SDL_mixer sizes 3D panning for the device's channel count but mixes in the requested one, so a request
        // with fewer channels than a surround device makes positional sounds write past the end of its mix buffer.
        // Open in the device's own format, then reopen only to bring it within the Config::Audio limits.
        _soundMixer = MIX_CreateMixerDevice(SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK, nullptr);

        // A machine without a sound device plays in silence. SDL's dummy driver takes as long as a real device, so sounds
        // still end when they should. A driver that was asked for by name must work, and is not replaced.
        // SDL reads the hint when its audio subsystem starts. MIX_Init() does not start it, but MIX_CreateMixerDevice() does,
        // and stops it again on failure. So the second call sees the new hint, unless other code keeps the subsystem running.
        const char* requestedDriver = SDL_GetHint(SDL_HINT_AUDIO_DRIVER);
        const bool silent = _soundMixer == nullptr && (requestedDriver == nullptr || requestedDriver[0] == '\0');
        SCOPE_EXIT
        {
            if (silent)
            {
                SDL_ResetHint(SDL_HINT_AUDIO_DRIVER);
            }
        };
        if (silent)
        {
            Console::warnfn(LOCALE_STR("SDL_NO_SOUND_DEVICE"), SDL_GetError());
            SDL_SetHint(SDL_HINT_AUDIO_DRIVER, "dummy");
            _soundMixer = MIX_CreateMixerDevice(SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK, nullptr);
        }

        SDL_AudioSpec spec{};
        if (_soundMixer == nullptr || !MIX_GetMixerFormat(_soundMixer, &spec))
        {
            Console::errorfn("{}", SDL_GetError());
            return ErrorCode::SDL_AUDIO_MIX_INIT_ERROR;
        }
        const I32 deviceChannels = spec.channels;
        const I32 deviceFrequency = spec.freq;
        spec.format = SDL_AUDIO_F32;
        spec.channels = std::max(spec.channels, Config::Audio::MIN_MIX_CHANNELS);
        spec.freq = std::min(spec.freq, Config::Audio::MAX_MIX_FREQUENCY_HZ);
        if (spec.channels != deviceChannels || spec.freq != deviceFrequency)
        {
            MIX_DestroyMixer(_soundMixer);
            _soundMixer = MIX_CreateMixerDevice(SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK, &spec);
        }
        _musicMixer = MIX_CreateMixerDevice(SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK, &spec);
        if (_musicMixer == nullptr || _soundMixer == nullptr )
        {
            Console::errorfn("{}", SDL_GetError());
            return ErrorCode::SDL_AUDIO_MIX_INIT_ERROR;
        }
        Console::printfn(LOCALE_STR( "LOG_SFX_SDL_MIXER_CHANNEL_S_HZ_DEVICE" ), spec.channels, spec.freq, deviceChannels, deviceFrequency);
        if (RenderSmokeTest::FixedCaptureStepRequested())
        {
            // A fixed-step capture runs slower than real time, so sounds from a device would drift from its frames
            MIX_DestroyMixer(_soundMixer);
            _offlineSpec = OFFLINE_SPEC;
            _soundMixer = MIX_CreateMixer(&_offlineSpec);
            if (_soundMixer == nullptr)
            {
                Console::errorfn("{}", SDL_GetError());
                return ErrorCode::SDL_AUDIO_MIX_INIT_ERROR;
            }
            Console::printfn(LOCALE_STR( "LOG_SFX_SDL_MIXER_OFFLINE" ), _offlineSpec.channels, _offlineSpec.freq);
        }
        _activeSongDetails._sfx = &_owner;
        _activeSongDetails._isMusic = true;
        _activeSongProperties = SDL_CreateProperties();
        if (_activeSongProperties == 0)
        {
            Console::errorfn("{}", SDL_GetError());
            return ErrorCode::SDL_AUDIO_MIX_INIT_ERROR;
        }

        _activeSong = MIX_CreateTrack(_musicMixer);
        if (_activeSong == nullptr)
        {
            Console::errorfn("{}", SDL_GetError());
            return ErrorCode::SDL_AUDIO_MIX_INIT_ERROR;
        }

        return ErrorCode::NO_ERR;
    }

    Console::errorfn("{}", SDL_GetError());
    return ErrorCode::SDL_AUDIO_INIT_ERROR;
}

void SDL_API::advanceOfflineMix(const U64 durationUS)
{
    // Game time stands still while the scene loads, and how many ticks that takes varies between runs
    if (_offlineSpec.freq == 0 || _soundMixer == nullptr || durationUS == 0u)
    {
        return;
    }

    const size_t frames = OfflineAudio::FramesPerTick(durationUS, to_U32(_offlineSpec.freq));
    const size_t offset = _offlineSamples.size();
    const size_t count = frames * to_size(_offlineSpec.channels);
    _offlineSamples.resize(offset + count, 0.f);
    const I32 bytes = to_I32(count * sizeof(F32));
    // MIX_Generate fills the whole buffer and returns how much of it any track mixed into, so only < 0 is a failure
    if (MIX_Generate(_soundMixer, _offlineSamples.data() + offset, bytes) < 0)
    {
        RenderSmokeTest::Fail( "audio_capture", SDL_GetError(), RenderSmokeTest::CAPTURE_FAILURE_EXIT );
    }
    // This tick shows in the frame that presents next
    _offlineTickPresents.push_back(RenderSmokeTest::PresentCount() + 1u);
}

void SDL_API::writeOfflineMix()
{
    if (_offlineSamples.empty())
    {
        return;
    }

    const U16 channels = to_U16(_offlineSpec.channels);
    const U32 frequencyHz = to_U32(_offlineSpec.freq);
    const std::string wav = OfflineAudio::EncodeWav(_offlineSamples, channels, frequencyHz);
    if (wav.empty())
    {
        RenderSmokeTest::Fail( "audio_capture", "The offline mix is too long for a WAV file",
                               RenderSmokeTest::CAPTURE_FAILURE_EXIT );
    }

    string ticks = "# tick present\n";
    for (size_t i = 0u; i < _offlineTickPresents.size(); ++i)
    {
        ticks.append(Util::StringFormat("{} {}\n", i, _offlineTickPresents[i]));
    }

    const std::string& output = RenderSmokeTest::OutputDirectory();
    const ResourcePath directory{ output };
    if (writeFile(directory, "audio.wav", wav.data(), wav.size(), FileType::BINARY) != FileError::NONE ||
        writeFile(directory, "audio-ticks.txt", ticks.data(), ticks.size(), FileType::TEXT) != FileError::NONE)
    {
        RenderSmokeTest::Fail( "audio_capture", "Unable to save the offline mix", RenderSmokeTest::CAPTURE_FAILURE_EXIT );
    }
    Console::printfn(LOCALE_STR( "LOG_SFX_SDL_OFFLINE_MIX_WRITTEN" ), _offlineTickPresents.size(), output);
}

void SDL_API::closeAudioAPI()
{
    writeOfflineMix();
    stopMusic();
    stopAllSounds();

    if (_activeSong != nullptr)
    {
        MIX_DestroyTrack(_activeSong);
        _activeSong = nullptr;
    }
    if (_activeSongProperties != 0)
    {
        SDL_DestroyProperties(_activeSongProperties);
        _activeSongProperties = 0;
    }

    _activeSongDetails._sfx = nullptr;
    _activeSongDetails._trackID = 0u;
    _activeSoundChannels.fill(nullptr);

    for ( auto& [key, entry] : _soundMap )
    {
        if ( entry._track != nullptr )
        {
            MIX_DestroyTrack( entry._track );
            entry._track = nullptr;
        }
        if ( entry._audio != nullptr )
        {
            MIX_DestroyAudio( entry._audio );
            entry._audio = nullptr;
        }
        if ( entry._properties != 0 )
        {
            SDL_DestroyProperties( entry._properties );
            entry._properties = 0;
        }
    }
    _soundMap.clear();

    for ( auto& [key, entry] : _musicMap )
    {
        if ( entry._audio != nullptr )
        {
            MIX_DestroyAudio( entry._audio );
        }
    }
    _musicMap.clear();

    if (_soundMixer)
    {
        MIX_DestroyMixer(_soundMixer);
        _soundMixer = nullptr;
    }

    if (_musicMixer)
    {
        MIX_DestroyMixer(_musicMixer);
        _musicMixer = nullptr;
    }

    MIX_Quit();
}


void SDL_API::playMusic(const Handle<AudioDescriptor> music)
{
    if (music == INVALID_HANDLE<AudioDescriptor>)
    {
        DIVIDE_UNEXPECTED_CALL();
    }

    ResourcePtr<AudioDescriptor> musicPtr = Get(music);
    startMusic( music, *musicPtr, loadMusic( music, *musicPtr ) );
}

void SDL_API::preloadMusic( const Handle<AudioDescriptor> music )
{
    if ( music == INVALID_HANDLE<AudioDescriptor> )
    {
        DIVIDE_UNEXPECTED_CALL();
    }

    ResourcePtr<AudioDescriptor> musicPtr = Get( music );
    DIVIDE_UNUSED( loadMusic( music, *musicPtr ) );
}

void SDL_API::playPreloadedMusic( const Handle<AudioDescriptor> music )
{
    const auto entry = _musicMap.find( to_U32( music ) );
    if ( entry != _musicMap.end() && entry->second._audio != nullptr )
    {
        ResourcePtr<AudioDescriptor> musicPtr = Get( music );
        if ( !musicPtr->dirty() )
        {
            startMusic( music, *musicPtr, entry->second._audio );
        }
    }
}

MIX_Audio* SDL_API::loadMusic( const Handle<AudioDescriptor> music, AudioDescriptor& descriptor )
{
    MusicEntry& musicEntry = _musicMap[to_U32(music)];
    const bool loaded = EnsureAudioLoaded(descriptor, musicEntry._audio, musicEntry._loadFailureReported,
                                          [this, &descriptor](const bool reportErrors)
                                          {
                                              const string musicPath = (descriptor.assetLocation() / descriptor.assetName()).string();
                                              return load_audio(_musicMixer, musicPath.c_str(), false, reportErrors);
                                          },
                                          MIX_DestroyAudio);
    return loaded ? musicEntry._audio : nullptr;
}

void SDL_API::startMusic( const Handle<AudioDescriptor> music, const AudioDescriptor& descriptor, MIX_Audio* audio )
{
    if ( audio != nullptr )
    {
        stopMusic();
        const F32 pan = CLAMPED(descriptor.stereoGain(), -1.f, 1.f);
        auto [left, right] = panToStereoEqualPower(pan);
        _activeSongDetails._trackID = to_U32(music);

        AudioPlaybackProperties playbackProps
        {
            ._details = &_activeSongDetails,
            ._mixer = _musicMixer,
            ._audio = audio,
            ._track = _activeSong,
            ._position = {
                descriptor.position().x,
                descriptor.position().y,
                descriptor.position().z
            },
            ._stereoGains = {
                .left = left,
                .right = right
            },
            ._properties = _activeSongProperties,
            ._volume = descriptor.volume() / 100.f,
            ._loop = descriptor.isLooping(),
            ._is3D = !descriptor.position().compare(VECTOR3_ZERO)
        };

        // Hold the mixer so a track started while paused never reaches the output.
        MIX_LockMixer(_musicMixer);
        if (playAudio(playbackProps) && _paused)
        {
            SDL_CHECKED(MIX_PauseTrack, _activeSong);
        }
        MIX_UnlockMixer(_musicMixer);
    }
}

void SDL_API::releaseMusic(const Handle<AudioDescriptor> music)
{
    const U32 id = to_U32(music);
    const auto entry = _musicMap.find(id);
    if (entry == _musicMap.end())
    {
        return;
    }

    if (_activeSong != nullptr && _activeSongDetails._trackID == id)
    {
        stopMusic();
        SDL_CHECKED(MIX_SetTrackAudio, _activeSong, nullptr);
    }
    if (entry->second._audio != nullptr)
    {
        MIX_DestroyAudio(entry->second._audio);
    }
    _musicMap.erase(entry);
}

SDL_API::SoundEntry* SDL_API::acquireSoundEntry(const Handle<AudioDescriptor> sound)
{
    if (sound == INVALID_HANDLE<AudioDescriptor> )
    {
        DIVIDE_UNEXPECTED_CALL();
    }

    const U32 soundKey = to_U32( sound );
    SoundMap::iterator it = _soundMap.find( soundKey );
    if ( it == std::end( _soundMap ) )
    {
        SoundEntry soundEntry{};
        soundEntry._track = MIX_CreateTrack( _soundMixer );
        soundEntry._properties = SDL_CreateProperties();
        if ( soundEntry._track == nullptr || soundEntry._properties == 0 )
        {
            Console::errorfn( "{}", SDL_GetError() );
            if ( soundEntry._track != nullptr )
            {
                MIX_DestroyTrack( soundEntry._track );
            }
            if ( soundEntry._properties != 0 )
            {
                SDL_DestroyProperties( soundEntry._properties );
            }
            return nullptr;
        }
        soundEntry._details._sfx = &_owner;
        soundEntry._details._trackID = soundKey;

        it = insert( _soundMap, soundKey, soundEntry ).first;
    }

    SoundEntry& soundEntry = it->second;
    ResourcePtr<AudioDescriptor> soundPtr = Get( sound );
    const bool loaded = EnsureAudioLoaded( *soundPtr, soundEntry._audio, soundEntry._loadFailureReported,
                                           [this, &soundPtr]( const bool reportErrors )
                                           {
                                               const string soundPath = (soundPtr->assetLocation() / soundPtr->assetName()).string();
                                               return load_audio( _soundMixer, soundPath.c_str(), true, reportErrors );
                                           },
                                           MIX_DestroyAudio );

    return loaded ? &soundEntry : nullptr;
}

bool SDL_API::preloadSound(const Handle<AudioDescriptor> sound)
{
    return acquireSoundEntry( sound ) != nullptr;
}

MIX_Point3D SDL_API::listenerSpace(const float3& worldPosition) const noexcept
{
    // Scaling by the reference distance keeps directions, and so the panning, unchanged
    const float3 position = _listenerView.transform( worldPosition ) / Config::Audio::REFERENCE_DISTANCE_M;
    // The mixer turns the direction into an index, which a non-finite value would send out of range
    if ( !std::isfinite( position.x ) || !std::isfinite( position.y ) || !std::isfinite( position.z ) )
    {
        return {};
    }
    return { position.x, position.y, position.z };
}

void SDL_API::updateSound(const Handle<AudioDescriptor> sound)
{
    const SoundMap::iterator it = _soundMap.find( to_U32( sound ) );
    if ( it == std::end( _soundMap ) || !(MIX_TrackPlaying( it->second._track ) || MIX_TrackPaused( it->second._track )) )
    {
        return;
    }

    SoundEntry& entry = it->second;
    ResourcePtr<AudioDescriptor> soundPtr = Get( sound );
    SDL_CHECKED( MIX_SetTrackGain, entry._track, soundPtr->volume() / 100.f );
    if ( entry._positional )
    {
        entry._worldPosition = soundPtr->position();
        const MIX_Point3D position = listenerSpace( entry._worldPosition );
        SDL_CHECKED( MIX_SetTrack3DPosition, entry._track, &position );
    }
}

void SDL_API::releaseSound(const Handle<AudioDescriptor> sound)
{
    const SoundMap::iterator it = _soundMap.find( to_U32( sound ) );
    if ( it == std::end( _soundMap ) )
    {
        return;
    }

    SoundEntry& entry = it->second;
    std::replace( std::begin( _activeSoundChannels ), std::end( _activeSoundChannels ), &entry, static_cast<SoundEntry*>( nullptr ) );
    MIX_DestroyTrack( entry._track );
    if ( entry._audio != nullptr )
    {
        MIX_DestroyAudio( entry._audio );
    }
    SDL_DestroyProperties( entry._properties );
    _soundMap.erase( it );
}

void SDL_API::setListener(const mat4<F32>& viewMatrix)
{
    if ( _listenerView == viewMatrix )
    {
        return;
    }

    _listenerView = viewMatrix;
    for ( const SoundEntry* entry : _activeSoundChannels )
    {
        if ( entry != nullptr && entry->_positional && (MIX_TrackPlaying( entry->_track ) || MIX_TrackPaused( entry->_track )) )
        {
            const MIX_Point3D position = listenerSpace( entry->_worldPosition );
            SDL_CHECKED( MIX_SetTrack3DPosition, entry->_track, &position );
        }
    }
}

bool SDL_API::playSound(const Handle<AudioDescriptor> sound)
{
    if (sound == INVALID_HANDLE<AudioDescriptor> )
    {
        DIVIDE_UNEXPECTED_CALL();
    }

    SoundEntry* soundEntryPtr = acquireSoundEntry( sound );
    if ( soundEntryPtr == nullptr )
    {
        return false;
    }

    // Restart in place: each entry has one track, so reuse its channel slot.
    I32 channel = -1;
    I32 freeChannel = -1;
    for ( U32 i = 0u; i < MAX_SOUND_BUFFERS; ++i )
    {
        SoundEntry* entry = _activeSoundChannels[i];
        if ( entry == soundEntryPtr )
        {
            channel = to_I32( i );
            break;
        }
        if ( freeChannel < 0 && (entry == nullptr || entry->_track == nullptr || !MIX_TrackPlaying( entry->_track )) )
        {
            freeChannel = to_I32( i );
        }
    }
    if ( channel < 0 )
    {
        channel = freeChannel;
    }

    if ( channel < 0 )
    {
        Console::warnfn(LOCALE_STR("WARNING_SDL_MAX_SOUND_CHANNELS"));
        return false;
    }

    SoundEntry& soundEntry = *soundEntryPtr;
    ResourcePtr<AudioDescriptor> soundPtr = Get( sound );

    const F32 pan = CLAMPED( soundPtr->stereoGain(), -1.f, 1.f );
    auto [left, right] = panToStereoEqualPower( pan );

    AudioPlaybackProperties playbackProps
    {
        ._details = &soundEntry._details,
        ._mixer = _soundMixer,
        ._audio = soundEntry._audio,
        ._track = soundEntry._track,
        ._position = listenerSpace( soundPtr->position() ),
        ._stereoGains = {
            .left = left,
            .right = right
        },
        ._properties = soundEntry._properties,
        ._volume = soundPtr->volume() / 100.f,
        ._loop = soundPtr->isLooping(),
        ._is3D = soundPtr->is3D()
    };

    if ( !playAudio( playbackProps ) )
    {
        return false;
    }

    _activeSoundChannels[to_U32( channel )] = &soundEntry;
    soundEntry._looping = soundPtr->isLooping();
    soundEntry._positional = soundPtr->is3D();
    soundEntry._worldPosition = soundPtr->position();
    return true;
}

void SDL_API::pauseMusic() noexcept
{
    _paused = true;
    if (_activeSong != nullptr && MIX_TrackPlaying(_activeSong))
    {
        MIX_PauseTrack(_activeSong);
    }
}

void SDL_API::resumeMusic() noexcept
{
    _paused = false;
    if (_activeSong != nullptr && MIX_TrackPaused(_activeSong))
    {
        MIX_ResumeTrack(_activeSong);
    }
}

void SDL_API::stopMusic() noexcept
{
    if (_musicMixer == nullptr)
    {
        return;
    }

    // Exclude mixer-thread finish callbacks between the check, ignore arm, and stop.
    MIX_LockMixer(_musicMixer);
    // A paused track is neither playing nor stopped, but stopping it still fires the stopped callback.
    if (_activeSong != nullptr && (MIX_TrackPlaying(_activeSong) || MIX_TrackPaused(_activeSong)))
    {
        _owner.ignoreNextMusicFinished();
        MIX_StopTrack(_activeSong, 0);
    }
    MIX_UnlockMixer(_musicMixer);
}

void SDL_API::stopAllSounds() noexcept
{
    for (SoundEntry* entry : _activeSoundChannels)
    {
        if (entry != nullptr && MIX_TrackPlaying(entry->_track))
        {
            MIX_StopTrack(entry->_track, 0);
        }
    }
}

void SDL_API::pauseAllSounds() noexcept
{
    for (SoundEntry* entry : _activeSoundChannels)
    {
        if (entry == nullptr || !MIX_TrackPlaying(entry->_track))
        {
            continue;
        }

        if (entry->_looping)
        {
            MIX_PauseTrack(entry->_track);
        }
        else
        {
            MIX_StopTrack(entry->_track, 0);
        }
    }
}

void SDL_API::resumeAllSounds() noexcept
{
    for (SoundEntry* entry : _activeSoundChannels)
    {
        if (entry != nullptr && MIX_TrackPaused(entry->_track))
        {
            MIX_ResumeTrack(entry->_track);
        }
    }
}

void SDL_API::setMusicVolume(const I8 gain) noexcept
{
    _musicGain = CLAMPED<F32>(gain / 100.f, 0.f, 2.f);
    MIX_SetMixerGain(_musicMixer, _musicGain);
}

void SDL_API::setSoundVolume(const I8 gain) noexcept
{
    _soundGain = CLAMPED<F32>(gain / 100.f, 0.f, 2.f);
    MIX_SetMixerGain(_soundMixer, _soundGain);
}

void SDL_API::trackFinished( [[maybe_unused]] const TrackDetails& details) noexcept
{
}

bool SDL_API::playAudio(const AudioPlaybackProperties& playback) const
{
    SDL_CHECKED(MIX_SetTrackAudio, playback._track, playback._audio);

    SDL_CHECKED(MIX_SetTrackStoppedCallback,
                playback._track,
                [](void* userData, [[maybe_unused]] MIX_Track* track)
                {
                    auto details = static_cast<AudioAPIWrapper::TrackDetails*>(userData);
                    details->_sfx->trackFinished(*details);

                },
                playback._details);

    SDL_CHECKED(SDL_SetNumberProperty, playback._properties, MIX_PROP_PLAY_LOOPS_NUMBER, playback._loop ? -1 : 0);
    SDL_CHECKED(MIX_SetTrackGain, playback._track, playback._volume);
    SDL_CHECKED(MIX_SetTrack3DPosition, playback._track, playback._is3D ? &playback._position : nullptr);
    SDL_CHECKED(MIX_SetTrackGain, playback._track, playback._volume);
    if (!playback._is3D)
    {
        SDL_CHECKED(MIX_SetTrackStereo, playback._track, &playback._stereoGains);
    }

    if (!MIX_PlayTrack(playback._track, playback._properties))
    {
        Console::errorfn("{}", SDL_GetError());
        return false;
    }

    return true;
}
}; //namespace Divide
