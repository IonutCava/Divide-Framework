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

local TARGET = vector.create(1.5, 2.5, -3.5)

local function expectPosition(handle: number, expected: vector, what: string)
    local actual = getPosition(handle)
    if vector.magnitude(actual - expected) > 1e-4 then
        checkFailed(`{what}: expected ({expected}), got ({actual})`)
    end
end

function checkLiveNodes()
    if yaw < 0 or pitch < 0 or roll < 0 or destroyed < 0 or light < 0 then
        checkFailed("findNode did not resolve every check node")
        return
    end

    setPosition(yaw, TARGET)
    expectPosition(yaw, TARGET, "getPosition after setPosition")

    -- Light calls on a node without a light do nothing
    setLightColour(yaw, vector.create(1, 0, 0))
    setLightIntensity(yaw, 5)
    setLightRange(yaw, 5)
    expectPosition(yaw, TARGET, "getPosition after light calls on a node without a light")

    -- An out-of-range colour is ignored without a light and rejected with one
    setLightColour(yaw, vector.create(2, 0, 0))
    if pcall(setLightColour, light, vector.create(2, 0, 0)) then
        checkFailed("setLightColour accepted an out-of-range colour for a live light")
    end

    setPosition(destroyed, TARGET)
    expectPosition(destroyed, TARGET, "getPosition on the node about to be destroyed")

    -- LightEngine checks that each one turns only about its own axis
    setRotation(yaw, 90, 0, 0)
    setRotation(pitch, 0, 90, 0)
    setRotation(roll, 0, 0, 90)
end

function checkDestroyedNode()
    -- A destroyed node's handle reads as the origin and ignores every call
    expectPosition(destroyed, vector.zero, "getPosition on a destroyed node")
    setPosition(destroyed, vector.one)
    setRotation(destroyed, 1, 2, 3)
    setScale(destroyed, vector.one)
    setLightColour(destroyed, vector.one)
    expectPosition(destroyed, vector.zero, "getPosition after calls on a destroyed node")

    -- Other handles keep working after the graph changed
    expectPosition(yaw, TARGET, "getPosition on a live node after another node was destroyed")
end
