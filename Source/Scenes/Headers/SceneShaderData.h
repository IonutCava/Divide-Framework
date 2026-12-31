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
#ifndef DVD_SCENE_SHADER_DATA_H_
#define DVD_SCENE_SHADER_DATA_H_

#include "Scenes/Headers/SceneState.h"
#include "Utility/Headers/Colours.h"
#include "Geometry/Material/Headers/MaterialEnums.h"

namespace Divide
{

class GFXDevice;

namespace GFX
{
    class CommandBuffer;
    struct MemoryBarrierCommand;
};

FWD_DECLARE_MANAGED_CLASS(ShaderBuffer);

constexpr U16 GLOBAL_PROBE_COUNT = 512u;

class SceneShaderData
{
    struct SceneShaderBufferData
    {
        // w - altitude
        float4 _sunDirection = {-0.3f, -0.8f, 0.5f, 1.f};
        // w - azimuth
        FColour4 _sunColour = DefaultColours::WHITE;
        // x,y,z - direction, w - speed
        float4 _windDetails = VECTOR4_ZERO;
        // x - elapsed game time (ms), y - elapsed app time (ms), z - material debug flag, w - game time at the rendered frame (s)
        float4 _appData = {0.f, 0.f, to_F32(MaterialDebugFlag::COUNT), 0.f};
        float4 _windGust = VECTOR4_ZERO; // See WindGustShaderData
        float4 _windGustRange = VECTOR4_ZERO;
        FogDetails _fogDetails{};
        WaterBodyData _waterEntities[GLOBAL_WATER_BODIES_COUNT] = {};
        // x,y - how far the wind has carried the clouds, z - height of the clouds' underside, w - strength (0 = off)
        float4 _cloudShadow = VECTOR4_ZERO;
        // Material preview: rgb - light of the sun, w - 1: lit by the scene, 0: by the studio
        float4 _previewLight = VECTOR4_ZERO;
        // x - intensity of the light of the sun, or of the moon at night, y - parallax quality in bits 0-1, self-shadow enable in bit 2, z - dusk (see Sun::Dusk), w - darkness (see Sun::Darkness)
        float4 _sunDetails = VECTOR4_ZERO;
        FColour4 _groundAlbedo = VECTOR4_ZERO; // Of the sky light's ground, w - unused
        float4 _hazeGlow = VECTOR4_ZERO; // x - distance at which it starts (m), y - its anisotropy, z,w - unused
        // Must match dvd_SceneData in sceneData.cmn
        float4 _padding[9];
    };
    static_assert(sizeof(SceneShaderBufferData) % Config::Shaders::MAX_UNIFORM_BUFFER_OFFSET_ALIGNMENT == 0u,
                  "SceneShaderBufferData must be padded to the largest uniform buffer offset alignment");

  public:
    explicit SceneShaderData(GFXDevice& context);

    void appData( const U32 elapsedGameTimeMS, const U32 elapsedAppTimeMS,
                  const MaterialDebugFlag materialDebugFlag, const U8 parallaxQuality, const bool selfShadow )
    {
        if (!COMPARE(_sceneBufferData._appData.x, to_F32(elapsedGameTimeMS)))
        {
            _sceneBufferData._appData.x = to_F32(elapsedGameTimeMS);
            _sceneDataDirty = true;
        }
        if (!COMPARE(_sceneBufferData._appData.y, to_F32(elapsedAppTimeMS)))
        {
            _sceneBufferData._appData.y = to_F32(elapsedAppTimeMS);
            _sceneDataDirty = true;
        }
        const F32 flags = to_F32( parallaxQuality | ( selfShadow ? 4u : 0u ) );
        if ( !COMPARE( _sceneBufferData._sunDetails.y, flags ) )
        {
            _sceneBufferData._sunDetails.y = flags;
            _sceneDataDirty = true;
        }
        setMaterialDebugFlag( materialDebugFlag );
    }

    void setMaterialDebugFlag( const MaterialDebugFlag materialDebugFlag ) noexcept
    {
        if (!COMPARE(_sceneBufferData._appData.z, to_F32(materialDebugFlag)))
        {
            _sceneBufferData._appData.z = to_F32(materialDebugFlag);
            _sceneDataDirty = true;
        }
    }

    void sunDetails(const float3& sunDirection, const FColour3& colour, const F32 altitude, const F32 azimuth) noexcept
    {
        if (_sceneBufferData._sunDirection.xyz != sunDirection ||
            _sceneBufferData._sunColour.rgb != colour ||
            !COMPARE(_sceneBufferData._sunDirection.w, altitude) ||
            !COMPARE(_sceneBufferData._sunColour.w, azimuth))
        {
            _sceneBufferData._sunDirection.set( sunDirection, altitude );
            _sceneBufferData._sunColour.set(colour, azimuth);
            _sceneDataDirty = true;
        }
    }

    void sunIntensity(const F32 intensity) noexcept
    {
        if (!COMPARE(_sceneBufferData._sunDetails.x, intensity))
        {
            _sceneBufferData._sunDetails.x = intensity;
            _sceneDataDirty = true;
        }
    }

    void nightfall( const F32 dusk, const F32 darkness ) noexcept
    {
        if ( !COMPARE( _sceneBufferData._sunDetails.z, dusk ) || !COMPARE( _sceneBufferData._sunDetails.w, darkness ) )
        {
            _sceneBufferData._sunDetails.z = dusk;
            _sceneBufferData._sunDetails.w = darkness;
            _sceneDataDirty = true;
        }
    }

    void hazeGlow( const F32 startDistance, const F32 anisotropy ) noexcept
    {
        const float4 glow{ startDistance, anisotropy, 0.f, 0.f };
        if ( _sceneBufferData._hazeGlow != glow )
        {
            _sceneBufferData._hazeGlow = glow;
            _sceneDataDirty            = true;
        }
    }

    [[nodiscard]] const float3& sunDirection() const noexcept
    {
        return _sceneBufferData._sunDirection.xyz;
    }

    void fogDetails(const FogDetails& details) noexcept
    {
        if (_sceneBufferData._fogDetails != details)
        {
            _sceneBufferData._fogDetails = details;
            _sceneDataDirty = true;
        }
    }

    void fogDensity(F32 density, F32 scatter) noexcept
    {
        CLAMP_01(density);
        CLAMP_01(scatter);
        if (!COMPARE(_sceneBufferData._fogDetails._colourAndDensity.a, density) ||
            !COMPARE(_sceneBufferData._fogDetails._colourSunScatter.a, scatter))
        {
            _sceneBufferData._fogDetails._colourAndDensity.a = density;
            _sceneBufferData._fogDetails._colourSunScatter.a = scatter;
            _sceneDataDirty = true;
        }
    }

    void windDetails(const F32 directionX, const F32 directionY, const F32 directionZ, const F32 speed) noexcept 
    {
        if (!COMPARE(_sceneBufferData._windDetails.x, directionX) ||
            !COMPARE(_sceneBufferData._windDetails.y, directionY) ||
            !COMPARE(_sceneBufferData._windDetails.z, directionZ) ||
            !COMPARE(_sceneBufferData._windDetails.w, speed))
        {
            _sceneBufferData._windDetails.set(directionX, directionY, directionZ, speed);
            _sceneDataDirty = true;
        }
    }

    void windGusts( const WindGustShaderData& gusts ) noexcept
    {
        if ( _sceneBufferData._windGust != gusts._gust || _sceneBufferData._windGustRange != gusts._range )
        {
            _sceneBufferData._windGust      = gusts._gust;
            _sceneBufferData._windGustRange = gusts._range;
            _sceneDataDirty = true;
        }
    }

    /// Game time at the frame about to be rendered, in seconds into the render clock's period (RenderClockSeconds).
    /// Set every frame, unlike appData.
    void renderTime( const F32 seconds ) noexcept
    {
        if ( !COMPARE( _sceneBufferData._appData.w, seconds ) )
        {
            _sceneBufferData._appData.w = seconds;
            _sceneDataDirty = true;
        }
    }

    void cloudShadow(const float4& details) noexcept
    {
        if (_sceneBufferData._cloudShadow != details)
        {
            _sceneBufferData._cloudShadow = details;
            _sceneDataDirty = true;
        }
    }

    void groundAlbedo( const FColour4& albedo ) noexcept
    {
        if ( _sceneBufferData._groundAlbedo != albedo )
        {
            _sceneBufferData._groundAlbedo = albedo;
            _sceneDataDirty = true;
        }
    }

    void previewLight( const float4& light ) noexcept
    {
        if ( _sceneBufferData._previewLight != light )
        {
            _sceneBufferData._previewLight = light;
            _sceneDataDirty = true;
        }
    }

    bool waterDetails(const U8 index, const WaterBodyData& data) noexcept
    {
        if (index < GLOBAL_WATER_BODIES_COUNT && _sceneBufferData._waterEntities[index] != data)
        {
            _sceneBufferData._waterEntities[index] = data;
            _sceneDataDirty = true;
            return true;
        }

        return false;
    }

    bool probeState(const U16 index, const bool state) noexcept
    {
        if (index < GLOBAL_PROBE_COUNT)
        {
            ProbeData& data = _probeData[index];
            const F32 fState = state ? 1.f : 0.f;
            if (!COMPARE(data._positionW.w, fState))
            {
                data._positionW.w = fState;
                _probeDataDirty = true;
                return true;
            }
        }

        return false;
    }

    bool probeData(const U16 index, const float3& center, const float3& halfExtents) noexcept
    {
        if (index < GLOBAL_PROBE_COUNT)
        {
            ProbeData& data = _probeData[index];
            if (data._positionW.xyz != center ||
                data._halfExtents.xyz != halfExtents)
            {
                data._positionW.xyz = center;
                data._halfExtents.xyz = halfExtents;
                _probeDataDirty = true;
            }
            return true;
        }

        return false;
    }

    void updateSceneDescriptorSet(GFX::CommandBuffer& bufferInOut, GFX::MemoryBarrierCommand& memCmdInOut );

  private:
      using ProbeBufferData = std::array<ProbeData, GLOBAL_PROBE_COUNT>;

      GFXDevice& _context;
      bool _sceneDataDirty = true;
      bool _probeDataDirty = true;
      SceneShaderBufferData _sceneBufferData;
      ProbeBufferData _probeData = {};
      /// Generic scene data that doesn't change per shader
      ShaderBuffer_uptr _sceneShaderData;
      ShaderBuffer_uptr _probeShaderData;
};
} //namespace Divide

#endif //DVD_SCENE_SHADER_DATA_H_
