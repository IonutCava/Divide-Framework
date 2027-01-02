-- Copyright (c) 2026 DIVIDE-Studio
local wall = findNode("Box_1")
local box = findNode("Box_3")
local down = vector.create(0, -90, 0)
local forward = vector.create(180, 0, 0)
local seed = 314
local step = 0

local function sample()
    seed = (seed * 16807) % 2147483647
    return seed / 2147483647
end

function tickImpacts()
    if step % 30 == 0 then
        local hit = vector.create(12 * sample() - 6, 4 * sample() - 2, -0.3)
        local floor = vector.create(33 + 10 * sample(), 0, 29 + 3 * sample())
        if wall >= 0 then
            spawnDecal( "greybox_bullet_holes",         -- name
                        hit,                            -- position
                        forward,                        -- yawPitchRoll
                        vector.create( 0.6, 0.6, 0.4 ), -- size
                        4,                              -- seconds
                        wall,                           -- handle
                        step / 30 % 16 )                -- variant
        end
        spawnDecal( "greybox_blood",                -- name
                    floor,                          -- position
                    down,                           -- yawPitchRoll
                    vector.create( 1.4, 1.4, 0.6 ), -- size
                    3,                              -- seconds
                    -1,                             -- handle
                    0 )                             -- variant
        if box >= 0 then
            spawnDecal( "greybox_blood",                -- name
                        vector.create( 0, 0.5, 0 ),     -- position
                        down,                           -- yawPitchRoll
                        vector.create( 0.7, 0.7, 0.3 ), -- size
                        1,                              -- seconds
                        box,                            -- handle
                        0 )                             -- variant
        end
    end
    step += 1
end
