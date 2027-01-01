// Copyright (c) 2026 DIVIDE-Studio
#pragma once
#ifndef DVD_SCRIPTING_SCENE_SOUNDS_H_
#define DVD_SCRIPTING_SCENE_SOUNDS_H_

namespace Divide {

class AudioDescriptor;
class SFXDevice;

/// The sounds a scene's script plays, by path under assets/sounds. A name has one voice as a one-shot and one as a
/// loop. Voices are freed with this object, which the audio device must outlive.
class SceneSounds
{
public:
    explicit SceneSounds( SFXDevice& sfx );
    ~SceneSounds();

    SceneSounds( const SceneSounds& ) = delete;
    SceneSounds& operator=( const SceneSounds& ) = delete;

    /// Call once per tick of advancing game time. Starts the loops requested since, and retries those that could not start.
    void onTick();

    /// Loads the one-shot voice ahead of use
    void preload( std::string_view name );
    /// Returns true if the sound started. No position means it is not placed in the world. Non-finite input is ignored.
    bool play( std::string_view name, const float3* worldPosition, F32 volume );
    /// Starts the loop on the next tick, or updates it if it already plays. Non-finite input is ignored.
    void loop( std::string_view name, const float3* worldPosition, F32 volume );
    /// Stops and unloads the loop
    void stopLoop( std::string_view name );

private:
    enum class Use : U8 { ONE_SHOT = 0, LOOP };
    struct Voice
    {
        U64 _key{ 0u };
        Handle<AudioDescriptor> _handle{ INVALID_HANDLE<AudioDescriptor> };
        U32 _retryTicks{ 0u }; ///< Ticks until the next attempt to start a pending loop
        Use _use{ Use::ONE_SHOT };
        bool _pending{ false };
        bool _playing{ false };
    };

    /// Loads the voice on first use
    [[nodiscard]] Voice* voice( std::string_view name, Use use );
    /// Returns an invalid handle if the sound cannot be played
    [[nodiscard]] Handle<AudioDescriptor> load( const string& name, Use use );
    void release( Handle<AudioDescriptor>& handle );

    fixed_vector<U64, Config::Scripting::MAX_FAILED_SOUNDS, false> _failedKeys; ///< Names that are not tried again
    vector<Voice> _voices;
    SFXDevice& _sfx;
};

} //namespace Divide

#endif //DVD_SCRIPTING_SCENE_SOUNDS_H_
