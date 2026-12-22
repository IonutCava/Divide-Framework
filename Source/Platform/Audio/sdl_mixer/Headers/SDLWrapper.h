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
#ifndef DVD_WRAPPER_SDL_H_
#define DVD_WRAPPER_SDL_H_

#include "Platform/Audio/Headers/AudioAPIWrapper.h"
#include <SDL3_mixer/SDL_mixer.h>

namespace Divide {

namespace Attorney { class MusicRemovalTestAccess; class SoundListenerTestAccess; }

class SDL_API final : public AudioAPIWrapper {
public:
    explicit SDL_API( PlatformContext& context, SFXDevice& owner );

    ErrorCode initAudioAPI() override;
    void closeAudioAPI() override;

    bool playSound(const Handle<AudioDescriptor> sound) override;
    bool preloadSound(const Handle<AudioDescriptor> sound) override;
    void updateSound(const Handle<AudioDescriptor> sound) override;
    void releaseSound(const Handle<AudioDescriptor> sound) override;
    void setListener(const mat4<F32>& viewMatrix) override;
    void advanceOfflineMix(U64 durationUS) override;
    void playMusic(const Handle<AudioDescriptor> music) override;

    void stopMusic() noexcept override;
    void releaseMusic( Handle<AudioDescriptor> music ) override;
    void pauseAllSounds() noexcept override;
    void resumeAllSounds() noexcept override;
    void stopAllSounds() noexcept override;
    void pauseMusic() noexcept override;
    void resumeMusic() noexcept override;

    void setMusicVolume(I8 gain) noexcept override;
    void setSoundVolume(I8 gain) noexcept override;

    PROPERTY_R(bool, paused, false);

protected:
    struct AudioPlaybackProperties
    {
        TrackDetails* _details;
        MIX_Mixer* _mixer{nullptr};
        MIX_Audio* _audio{ nullptr };
        MIX_Track* _track{ nullptr };
        MIX_Point3D _position{};
        MIX_StereoGains _stereoGains{};
        SDL_PropertiesID _properties{0};
        F32 _volume{ 1.f };
        bool _loop{ false };
        bool _is3D{ false };
    };

    void trackFinished(const TrackDetails& details) noexcept override;

    bool playAudio(const AudioPlaybackProperties& playback) const;
private:
    void preloadMusic( Handle<AudioDescriptor> music ) override;
    void playPreloadedMusic( Handle<AudioDescriptor> music ) override;
    friend class Attorney::MusicRemovalTestAccess;
    friend class Attorney::SoundListenerTestAccess;

    struct SoundEntry
    {
        MIX_Audio* _audio = nullptr;
        MIX_Track* _track = nullptr;
        TrackDetails _details{};
        SDL_PropertiesID _properties{ 0 };
        float3 _worldPosition{ VECTOR3_ZERO };
        bool _loadFailureReported{ false };
        bool _looping{ false };
        bool _positional{ false };
    };

    struct MusicEntry
    {
        MIX_Audio* _audio = nullptr;
        bool _loadFailureReported{ false };
    };

    /// The mixer listens from the origin down -Z with +Y up, as view space does
    [[nodiscard]] MIX_Point3D listenerSpace(const float3& worldPosition) const noexcept;
    [[nodiscard]] SoundEntry* acquireSoundEntry(Handle<AudioDescriptor> sound);
    [[nodiscard]] MIX_Audio* loadMusic( Handle<AudioDescriptor> music, AudioDescriptor& descriptor );
    void startMusic( Handle<AudioDescriptor> music, const AudioDescriptor& descriptor, MIX_Audio* audio );
    void writeOfflineMix();

    using MusicMap = hashMap<U32, MusicEntry>;
    using SoundMap = hashMap<U32, SoundEntry>;

    mat4<F32> _listenerView{ MAT4_IDENTITY };
    SFXDevice& _owner;
    F32 _musicGain = 1.f;
    F32 _soundGain = 1.f;
    MusicMap _musicMap;
    SoundMap _soundMap;
    /// Interleaved samples of a fixed-step frame capture, and the present that shows each of its simulation ticks
    vector<F32> _offlineSamples;
    vector<U32> _offlineTickPresents;
    /// Zero unless this run mixes offline
    SDL_AudioSpec _offlineSpec{};
    MIX_Mixer* _musicMixer = nullptr;
    MIX_Mixer* _soundMixer = nullptr;
    MIX_Track* _activeSong = nullptr; 
    std::array<SoundEntry*, MAX_SOUND_BUFFERS> _activeSoundChannels{};
    SDL_PropertiesID _activeSongProperties{0};
    TrackDetails _activeSongDetails{};
};

};  // namespace Divide

#endif //DVD_WRAPPER_SDL_H_
