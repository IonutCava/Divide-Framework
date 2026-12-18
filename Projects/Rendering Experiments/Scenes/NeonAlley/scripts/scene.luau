-- Copyright (c) 2026 DIVIDE-Studio

-- Mesh 2 is the Ice tubing in NoodleTubes.glb. The canopy has its own circuit.
local tubes = findNode("Noodle_2")
local spill = findNode("Noodles")
-- Preserve the authored hue, but set absolute levels. Hot reload can read
-- a dimmed sign in the middle of either dip.
local colour = getEmissive(tubes)
local peak = math.max(colour.X, colour.Y, colour.Z)
local emission = if peak > 0 then colour * (13 / peak) else vector.zero
local intensity = 0.48
local phase = 0
local previous = -1

-- Enable only with neon-alley-walk.camtrack, driven at one simulation tick per present.
local recordingWalk = false
local walkTime = 0
local fadeStarted = false

-- The lens is mesh 11 (LampBlue) of the street shell.
local bridge = findNode("Steps")
local lens = findNode("Architecture_11")
-- Use authored peaks so a reload during a brownout cannot latch a dim value.
local bridgePower = 8
local lensEmission = vector.create(0.254152, 0.686685, 1) * 4
local previousBridge = -1
local bridgeTubes = findNode("Bridge_7")
local leftPanel = findNode("Warm2")
local rightPanel = findNode("Warm3")
local arrowRim = findNode("Arrows_2")
local arrows = findNode("Arrows_5")
local arrowSpill = findNode("Purple")
local tubeGlow = vector.create(1, 0.672443, 0.356400) * 3.1
local panelColour = vector.create(1, 0.62, 0.28)
local rimGlow = vector.create(0.445201, 0.107023, 0.745404) * 0.85
local arrowGlow = vector.create(0.617207, 0.124772, 1) * 10

local function walkDropout(t: number): boolean
    return (t >= 17.60 and t < 17.70)
        or (t >= 17.90 and t < 18.10)
        or (t >= 18.67 and t < 18.74)
        or (t >= 19.00 and t < 19.14)
end

local function updateBridge(level: number)
    if level ~= previousBridge then
        setLightIntensity(bridge, bridgePower * level)
        setEmissive(lens, lensEmission * level)
        -- Rectangular panels use radiance times RGB. Modulate the colour
        -- uniformly, leaving the authored radiance and hue intact.
        local power = if recordingWalk then 1 else math.min(level, 1)
        setEmissive(bridgeTubes, tubeGlow * power)
        setLightColour(leftPanel, panelColour * power)
        setLightColour(rightPanel, panelColour * power)
        setEmissive(arrowRim, rimGlow * power)
        setEmissive(arrows, arrowGlow * power)
        setLightIntensity(arrowSpill, 0.22 * power)
        previousBridge = level
    end
end

-- Anchor to the emitter so reloading midway through a sway never moves the centre.
local fireLight = findNode("FlameLight")
local flameBase = getPosition(findNode("Fire"))
local function animateFire(t: number)
    -- Whole cycles over six seconds keep the motion continuous across the loop.
    local angle = t * (2 * math.pi / 6)
    local surge = 0.65 * math.sin(5 * angle) + 0.35 * math.sin(11 * angle + 1.2)
    local flutter = 0.6 * math.sin(19 * angle + 0.7) + 0.4 * math.sin(31 * angle)
    local offset = vector.create(
        0.075 * math.sin(4 * angle) + 0.032 * math.sin(13 * angle),
        0.30 + 0.086 * surge + 0.026 * flutter,
        0.06 * math.sin(7 * angle + 0.4) + 0.03 * math.sin(17 * angle)
    )
    setPosition(fireLight, flameBase + offset)
    setLightIntensity(fireLight, 1.8 * (1 + 0.24 * surge + 0.13 * flutter))
end

-- A brief dip, then a weaker echo. Leave both ends of the loop at full power.
local function walkBrightness(t: number): number
    if t >= 1.90 and t < 2.00 then
        return 0.14
    elseif t >= 2.083 and t < 2.15 then
        return 0.46
    end
    return 1
end

-- Both fixtures see the same fault. The spotlight driver holds charge longer
-- and cuts out below its operating threshold. The tubes can still glow.
local bridgeLag = 4 / 30
local function supply(t: number): number
    if t < 1.37 or t >= 3.48 then
        return 1
    end

    -- A short sag, a broken contact, then a weak, uneven recovery.
    if t < 1.47 then return 0.49 end
    if t < 1.61 then return 0.83 end
    if t < 1.70 then return 0.035 end
    if t < 1.78 then return 0.39 end
    if t < 1.90 then return 0.13 end
    if t < 2.13 then return 0.76 + 0.10 * math.sin(57 * t) end

    -- The circuit drops again. A brief restart fails to hold.
    if t < 2.21 then return 0.29 end
    if t < 2.52 then return 0.014 end
    if t < 2.61 then return 0.51 end
    if t < 2.70 then return 0.095 end
    if t < 2.96 then return 0.023 + 0.009 * math.sin(41 * t) end

    -- Hesitate, strike, then settle from a short overshoot.
    if t < 3.04 then return 0.18 end
    if t < 3.12 then return 0.087 end
    if t < 3.21 then return 0.57 end
    return 1 + 0.22 * ((3.48 - t) / 0.27) ^ 2
end

-- In the stationary shot the fault begins earlier to leave a beat of darkness
-- before the loop restarts. Time both cuts from the end of the bridge overshoot.
local lead = 0.75
local signCut = 3.48 + bridgeLag - lead + 1.5
local doorCut = signCut + 0.5
local shopCut = doorCut + 0.5
local blade = findNode("Blade_2")
local rose = findNode("Rose")
-- The warm grilles above the doors share a mesh with the stair header.
local windows = findNode("Architecture_6")
local grilles = findNode("Architecture_8")
local lamps = findNode("Architecture_13")
local doors = {
    findNode("Door0L"), findNode("Door0R"),
    findNode("Door1L"), findNode("Door1R"),
    findNode("Door2L"), findNode("Door2R"),
}
local pink = vector.create(1, 0.006049, 0.177888) * 23
local windowGlow = vector.create(1, 0.274677, 0.033105) * 0.049
local grilleGlow = vector.create(1, 0.250158, 0.019382) * 0.29
local amber = vector.create(1, 0.351533, 0.070360) * 1.65
local signOff: boolean? = nil
local lampsOff: boolean? = nil

-- The awning tubes and both lights beyond the bridge go out together.
-- Night0 and Night1 still provide sky fill in the foreground.
local awning = findNode("Awning_5")
local stripLeft = findNode("Ice0")
local stripRight = findNode("Ice1")
local rearFill = findNode("Night2")
local stairLight = findNode("Exit")
local stripGlow = vector.create(0.019382, 1, 1) * 4.2
local stripColour = vector.create(0.025, 0.91, 1)
local rearColour = vector.create(0.16, 0.26, 0.48)
local shopOff: boolean? = nil

local function updateOutage(t: number)
    local cutSign = t >= signCut
    if cutSign ~= signOff then
        setEmissive(blade, if cutSign then vector.zero else pink)
        setLightIntensity(rose, if cutSign then 0 else 0.34)
        signOff = cutSign
    end

    local cutDoors = t >= doorCut
    if cutDoors ~= lampsOff then
        setEmissive(windows, if cutDoors then vector.zero else windowGlow)
        setEmissive(grilles, if cutDoors then vector.zero else grilleGlow)
        setEmissive(lamps, if cutDoors then vector.zero else amber)
        for _, light in ipairs(doors) do
            setLightIntensity(light, if cutDoors then 0 else 0.39)
        end
        lampsOff = cutDoors
    end

    local cutShop = t >= shopCut
    if cutShop ~= shopOff then
        setEmissive(awning, if cutShop then vector.zero else stripGlow)
        local colour = if cutShop then vector.zero else stripColour
        setLightColour(stripLeft, colour)
        setLightColour(stripRight, colour)
        setLightColour(rearFill, if cutShop then vector.zero else rearColour)
        setLightIntensity(stairLight, if cutShop then 0 else 0.145)
        shopOff = cutShop
    end
end

function updateScene(deltaSeconds: number)
    phase = (phase + deltaSeconds) % 6
    animateFire(phase)
    local level
    if recordingWalk then
        walkTime += deltaSeconds
        updateBridge(if walkDropout(walkTime) then 0 else 1)
        if not fadeStarted and walkTime >= 22.6 then
            fadeStarted = fadeToBlack(1.8)
        end
        level = walkBrightness(phase)
    else
        local t = (phase + lead) % 6
        level = supply(t)
        local delayed = supply((t - bridgeLag) % 6)
        updateBridge(if delayed < 0.32 then 0 else delayed * delayed)
    end
    updateOutage(if recordingWalk then 0 else phase)
    if level ~= previous then
        setEmissive(tubes, emission * level)
        setLightIntensity(spill, intensity * level)
        previous = level
    end
end
