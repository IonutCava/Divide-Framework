-- LightEngine animated light field: motion and colour cycling.
--
-- LightEngine::postLoadMainThread() in Source/Scenes/LightEngine/LightEngine.cpp
-- runs this script once every scene node exists, then
-- LightEngine::updateSceneStateInternal() calls animateLights(deltaSeconds) on
-- every fixed simulation step. It provides:
--
--   lightGridRows, lightGridCols : size of the point-light grid it created,
--                                  named "Light_point_<row>_<col>"
--   lightGridStart, lightGridSpacing, lightGridHeight : the grid layout, in metres;
--                                  light <row>_<col> rests at
--                                  (start + spacing * row, height, start + spacing * col)
--   the generic scene-node calls from Source/Scripting/Headers/SceneScriptBindings.h
--   (findNode, setPosition, setLightColour, ...)
--
-- The C++ side owns the grid layout; this script owns all time-based motion
-- and colour. Tuning lives below: saving this file in a non-shipping build
-- reloads it at the next frame start and restarts the animation from the grid
-- layout. Home positions come from the layout, never from the lights' current
-- positions, which have already moved by the time a reload runs.
--
-- animateLights allocates nothing: it only does arithmetic on numbers and
-- vectors and passes them to bound calls.

-- Tuning
local ORBIT_RADIUS = 37.5 -- m, horizontal orbit amplitude
local BOB_HEIGHT = 6.25   -- m, vertical bob amplitude
local SPIN_RATE = 1.0     -- rad/s, one orbit about every 6 s
local COLOUR_RATE = 0.25  -- hue cycles per second

local TWO_PI = 2 * math.pi

local lights = {}
local homes = {}
for row = 0, lightGridRows - 1 do
    for col = 0, lightGridCols - 1 do
        local light = findNode(`Light_point_{row}_{col}`)
        if light >= 0 then
            table.insert(lights, light)
            table.insert(homes, vector.create(lightGridStart + lightGridSpacing * row, lightGridHeight, lightGridStart + lightGridSpacing * col))
        end
    end
end

local lightCount = #lights
print(`LightEngine: animating {lightCount} lights`)

local phase = 0.0
local colourTime = 0.0

-- hue in [0, 1) -> colour vector, value and saturation fixed at 1
local function hueToRgb(h: number): vector
    local hp = h - math.floor(h)
    local sector = math.floor(hp * 6.0)
    local frac = hp * 6.0 - sector
    if sector == 0 then
        return vector.create(1.0, frac, 0.0)
    elseif sector == 1 then
        return vector.create(1.0 - frac, 1.0, 0.0)
    elseif sector == 2 then
        return vector.create(0.0, 1.0, frac)
    elseif sector == 3 then
        return vector.create(0.0, 1.0 - frac, 1.0)
    elseif sector == 4 then
        return vector.create(frac, 0.0, 1.0)
    end
    return vector.create(1.0, 0.0, 1.0 - frac)
end

function animateLights(deltaSeconds: number)
    phase = math.fmod(phase + deltaSeconds * SPIN_RATE, TWO_PI)
    colourTime = math.fmod(colourTime + deltaSeconds * COLOUR_RATE, 1.0)

    for i = 1, lightCount do
        -- Alternate lights orbit in opposite directions
        local angle = if i % 2 == 1 then phase else -phase
        local offset = vector.create(ORBIT_RADIUS * math.cos(angle), BOB_HEIGHT * math.sin(angle), ORBIT_RADIUS * math.sin(angle))
        setPosition(lights[i], homes[i] + offset)
        setLightColour(lights[i], hueToRgb(colourTime + (i - 1) / lightCount))
    end
end
