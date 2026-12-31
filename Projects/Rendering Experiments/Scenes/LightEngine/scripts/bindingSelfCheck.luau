-- LightEngine scene-node binding self-check, run only by framework smoke runs.
--
-- LightEngine::load() in Source/Scenes/LightEngine/LightEngine.cpp adds four
-- nodes without lights when a smoke run is active. LightEngine then calls
-- checkLiveNodes() on the first fixed step, removes BindingCheck_Destroyed,
-- and calls checkDestroyedNode() once the node is gone. It also checks the
-- rotations set here and fails the smoke run on any mismatch. checkFailed is
-- bound by LightEngine for this script only.

local yaw = findNode("BindingCheck_Yaw")
local pitch = findNode("BindingCheck_Pitch")
local roll = findNode("BindingCheck_Roll")
local destroyed = findNode("BindingCheck_Destroyed")
local light = findNode("Light_point_0_0")
local area = findNode("AreaEmitter")
local spot = findNode("SpotEmitter")

local TARGET = vector.create(1.5, 2.5, -3.5)
local BASE_EMISSION = vector.create(0.25, 0.5, 2)

local function expectPosition(handle: number, expected: vector, what: string)
    local actual = getPosition(handle)
    if vector.magnitude(actual - expected) > 1e-4 then
        checkFailed(`{what}: expected ({expected}), got ({actual})`)
    end
end

local function expectNoRectangle(handle: number)
    setRectangleRadiance(handle, 7)
    setRectangleRadiance(handle, -1)
    if getRectangleRadiance(handle) ~= 0 then
        checkFailed("A node without an active rectangle returned radiance")
    end
end

-- LightEngine checks the final value against the component and restores the original.
local function checkRectangle(original: number, target: number)
    if getRectangleRadiance(area) ~= original then
        checkFailed("getRectangleRadiance did not read the authored radiance")
    end
    for _, value in { 0, target } do
        setRectangleRadiance(area, value)
        if getRectangleRadiance(area) ~= value then
            checkFailed(`Rectangle radiance did not round trip: {value}`)
        end
    end
    for _, value in { -1, -1e-60, 0/0, math.huge, -math.huge, 1e40 } do
        if pcall(setRectangleRadiance, area, value) or getRectangleRadiance(area) ~= target then
            checkFailed(`Invalid rectangle radiance was accepted or changed the light: {value}`)
        end
    end
end

function checkLiveNodes(originalRadiance: number, targetRadiance: number)
    if yaw < 0 or pitch < 0 or roll < 0 or destroyed < 0 or light < 0 or area < 0 or spot < 0 then
        checkFailed("findNode did not resolve every check node")
        return
    end

    setPosition(yaw, TARGET)
    snapTransform(yaw)
    expectPosition(yaw, TARGET, "getPosition after setPosition")

    -- Light calls on a node without a light do nothing
    setLightColour(yaw, vector.create(1, 0, 0))
    setLightIntensity(yaw, 5)
    setLightRange(yaw, 5)
    expectPosition(yaw, TARGET, "getPosition after light calls on a node without a light")

    expectNoRectangle(yaw)
    expectNoRectangle(light)
    expectNoRectangle(spot)
    checkRectangle(originalRadiance, targetRadiance)

    -- An out-of-range colour is ignored without a light and rejected with one
    setLightColour(yaw, vector.create(2, 0, 0))
    if pcall(setLightColour, light, vector.create(2, 0, 0)) then
        checkFailed("setLightColour accepted an out-of-range colour for a live light")
    end

    local intensity = getLightIntensity(light)
    setLightIntensity(light, 3.5)
    if intensity <= 0 or getLightIntensity(light) ~= 3.5 or getLightIntensity(yaw) ~= 0 then
        checkFailed("getLightIntensity did not reflect the live light")
    end
    setLightIntensity(light, intensity)

    setEmissive(yaw, vector.create(-1, 0, 0))
    if getEmissive(yaw) ~= vector.zero then
        checkFailed("a node without a material reported emission")
    end

    local base = getEmissive(destroyed)
    if base ~= BASE_EMISSION then
        checkFailed("getEmissive did not read the authored HDR colour")
    end
    setEmissive(destroyed, vector.zero)
    if getEmissive(destroyed) ~= vector.zero then
        checkFailed("setEmissive did not turn emission off")
    end
    setEmissive(destroyed, base * 4)
    for _, invalid in { vector.create(-1, 0, 0), vector.create(0, math.huge, 0), vector.create(0, 0, 0/0) } do
        if pcall(setEmissive, destroyed, invalid) or getEmissive(destroyed) ~= base * 4 then
            checkFailed("setEmissive failed to reject an invalid channel without changing emission")
        end
    end
    if getEmissive(roll) ~= base then
        checkFailed("setEmissive changed another instance of the same box")
    end

    setPosition(destroyed, TARGET)
    expectPosition(destroyed, TARGET, "getPosition on the node about to be destroyed")

    -- LightEngine checks that each one turns only about its own axis
    setRotation(yaw, 90, 0, 0)
    setRotation(pitch, 0, 90, 0)
    setRotation(roll, 0, 0, 90)
end

-- LightEngine compares player 0's effects with these values. Player 3 is not in the game.
function setEffects()
    if not setPlayerNoise(0, 0.25) or not setPlayerFade(0, 0.75, vector.create(0, 0, 1)) then
        checkFailed("a call for player 0's effects was refused")
    end
    if setPlayerNoise(3, 1) then
        checkFailed("a missing player accepted effects")
    end
end

function clearEffects()
    if not clearPlayerEffects(0) then
        checkFailed("clearPlayerEffects was refused for player 0")
    end
end

function checkDestroyedNode()
    -- A destroyed node's handle reads as the origin and ignores every call
    expectPosition(destroyed, vector.zero, "getPosition on a destroyed node")
    setPosition(destroyed, vector.one)
    setRotation(destroyed, 1, 2, 3)
    setScale(destroyed, vector.one)
    snapTransform(destroyed)
    setLightColour(destroyed, vector.one)
    expectNoRectangle(destroyed)
    setEmissive(destroyed, vector.one)
    if getEmissive(destroyed) ~= vector.zero or getLightIntensity(destroyed) ~= 0 or getEmissive(roll) ~= BASE_EMISSION then
        checkFailed("emission or intensity handles did not survive node removal correctly")
    end
    expectPosition(destroyed, vector.zero, "getPosition after calls on a destroyed node")

    -- Other handles keep working after the graph changed
    expectPosition(yaw, TARGET, "getPosition on a live node after another node was destroyed")
end
