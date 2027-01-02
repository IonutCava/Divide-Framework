/*
   Copyright (c) 2018 DIVIDE-Studio
   Copyright (c) 2009 Ionut Cava

   This file is part of DIVIDE Framework.

   Permission is hereby granted, free of charge, to any person obtaining a copy
   of this software
   and associated documentation files (the "Software"), to deal in the Software
   without restriction,
   including without limitation the rights to use, copy, modify, merge, publish,
   distribute, sublicense,
   and/or sell copies of the Software, and to permit persons to whom the
   Software is furnished to do so,
   subject to the following conditions:

   The above copyright notice and this permission notice shall be included in
   all copies or substantial portions of the Software.

   THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
   IMPLIED,
   INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY, FITNESS FOR A
   PARTICULAR PURPOSE AND NONINFRINGEMENT.
   IN NO EVENT SHALL THE AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM,
   DAMAGES OR OTHER LIABILITY,
   WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM, OUT OF OR
   IN CONNECTION WITH THE SOFTWARE
   OR THE USE OR OTHER DEALINGS IN THE SOFTWARE.

 */

#pragma once
#ifndef DVD_SFX_DEVICE_H
#define DVD_SFX_DEVICE_H

#include "AudioAPIWrapper.h"
#include "Core/Headers/KernelComponent.h"

namespace Divide {

namespace Attorney { class MusicRemovalTestAccess; class SoundListenerTestAccess; }

/// Decides whether a finished music track advances the playlist. Written from the audio thread, read at frame start.
class MusicAdvanceState
{
public:
    void ignoreNextFinished() noexcept { _ignoreNext.store(true); }

    void onMusicFinished() noexcept
    {
        if (!_ignoreNext.exchange(false))
        {
            _advance.store(true);
        }
    }

    [[nodiscard]] bool consumeAdvance() noexcept { return _advance.exchange(false); }

private:
    std::atomic_bool _advance{ false };
    std::atomic_bool _ignoreNext{ false };
};

class MusicPlaybackGate
{
public:
    [[nodiscard]] bool requestPlayback() noexcept
    {
        if ( _ready )
        {
            _pending = false;
            return true;
        }

        _pending = true;
        return false;
    }

    void setReady( const bool ready ) noexcept
    {
        _ready = ready;
    }

    [[nodiscard]] bool consumePendingPlayback() noexcept
    {
        return _ready && std::exchange( _pending, false );
    }

    void cancelPending() noexcept
    {
        _pending = false;
    }

private:
    bool _ready{ true };
    bool _pending{ false };
};

class SFXDevice final : public AudioAPIWrapper {
public:
    enum class AudioAPI : U8 {
        FMOD,
        OpenAL,
        SDL,
        COUNT
    };

    explicit SFXDevice( PlatformContext& context );

    ~SFXDevice() override;

    [[nodiscard]] ErrorCode initAudioAPI() override;
    void closeAudioAPI() override;

    void setAudioState(const AudioState& state) noexcept { _state = state; }
    [[nodiscard]] AudioState& getActiveAudioState() noexcept { return _state; }

    void idle();
    bool playSound( Handle<AudioDescriptor> sound ) override;
    bool preloadSound( Handle<AudioDescriptor> sound ) override;
    void updateSound( Handle<AudioDescriptor> sound ) override;
    void releaseSound( Handle<AudioDescriptor> sound ) override;
    void setListener( const mat4<F32>& viewMatrix ) override;
    void advanceOfflineMix( U64 durationUS ) override;
    void playMusic( Handle<AudioDescriptor> music ) override;
    void setMusicPlaybackReady( bool ready );
    [[nodiscard]] bool musicEnabled() const noexcept;
    // Persists the choice in the configuration; enabling restarts playlist 0, disabling stops the current track.
    void setMusicEnabled( bool enabled );
    void setSimulationPaused( bool paused );
    [[nodiscard]] bool simulationPaused() const noexcept { return _simulationPaused; }

    void pauseMusic() override;
    void resumeMusic() override;
    void stopMusic() override;
    void pauseAllSounds() override;
    void resumeAllSounds() override;
    void stopAllSounds() override;
    void setMusicVolume(I8 value) override;
    void setSoundVolume(I8 value) override;

    void ignoreNextMusicFinished() noexcept { _musicAdvance.ignoreNextFinished(); }

    void addMusic(U32 playlistEntry, Handle<AudioDescriptor> music);
    // Drops every playlist reference to a handle that is about to be destroyed by its owner
    void removeMusic(Handle<AudioDescriptor> music);
    [[nodiscard]] size_t musicTrackCount(U32 playlistEntry) const;
    [[nodiscard]] bool playMusic(U32 playlistEntry);
    [[nodiscard]] bool playMusic(const MusicPlaylist& playlist);

    void dumpPlaylists();

    PROPERTY_RW(AudioAPI, apiID, AudioAPI::COUNT);

protected:
    friend class SDL_API;
    friend class Attorney::MusicRemovalTestAccess;
    friend class Attorney::SoundListenerTestAccess;
    void trackFinished(const TrackDetails& details) noexcept override;

    [[nodiscard]] bool frameStarted( const FrameEvent& evt ) override;

protected:
    AudioState _state;

    MusicPlaylists _musicPlaylists;
    MusicPlaylist _currentPlaylist;

private:
    AudioAPIWrapper_uptr _api;
    MusicAdvanceState _musicAdvance;
    MusicPlaybackGate _musicPlaybackGate;
    Handle<AudioDescriptor> _pendingMusic = INVALID_HANDLE<AudioDescriptor>;
    bool _pendingDirectMusic{ false };
    bool _simulationPaused = false;
    bool _musicPaused = false;
};

};  // namespace Divide

#endif //DVD_SFX_DEVICE_H
