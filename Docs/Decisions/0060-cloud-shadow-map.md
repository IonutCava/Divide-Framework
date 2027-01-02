# 0060 · Shadows of the procedural clouds

<!-- Copyright (c) 2026 DIVIDE-Studio -->

Adopted.

## Context

The procedural clouds are a density field that the sky shader marches. They are not scene nodes, so they never reach the shadow cascades, and the cascades end long before the clouds do. Marching the clouds again for every lit pixel is far too expensive. Shadows drawn from an unrelated scrolling texture would be cheap, but would not match the clouds overhead.

The noise and the weather pattern both repeat, and they share one [repeat distance](../../Source/EngineConfig.h). The wind only slides the pattern. The clouds do change shape and cover all the time, though only slowly.

## Decision

Keep one [map](../../Source/Environment/Sky/Headers/CloudShadowMap.h) of how much sunlight gets through the clouds. It covers one repeat of the pattern and tiles over the whole world. A texel stands for the ray towards the sun that crosses a fixed height inside the cloud layer at that place in the pattern. The height lies near the middle of the clouds' mass, so a shadow stays nearly in place between two redraws while the light turns. The sky and the map read the shape of the clouds from the same [shader source](../../Assets/Shaders/glsl/common/clouds.cmn), so a shadow always belongs to a cloud that can be seen.

Lit surfaces follow the ray towards the sun up to that height, take off the distance the wind has carried the pattern and read the map there. Wind therefore never redraws it. When the sun or the clouds change, redraw a strip of rows per frame and carry on where the last strip ended. Remember what each strip was drawn with. While the shadows in the next strip have shifted far since then, as they do when the light races across the sky, redraw it in the same frame, up to a [limit](../../Source/EngineConfig.h). Otherwise the whole view would jump each time a slow redraw came round to it. Draw the whole map at once the first time, so that a scene does not start without its shadows, and again when a scene that sets the time itself jumps to another one.

Shade only the light of the day and night cycle. Fade the shadows out for a low light together with the clouds, which the sky hides towards the horizon. Keep the strength in the scene's sky settings, with 0 as off.

Give the map its own slot in the per-frame descriptor set. It changes with the frame, not with the draw or the pass, and every lit surface reads it. Sharing a slot would mean packing it into a texture of another size, format and wrap mode. Putting it in a cascade layer or in the world AO target would tie it to maps that follow the camera. **This takes the last per-frame slot that a 16-entry layout allows.** The next feature that needs a texture for the whole frame should first merge existing ones, for example the three decal arrays or the two image-based lighting cubes, or raise the limit after checking the devices that Divide supports.

## Consequences

Memory and the cost of a lookup do not depend on the size of the world. The first draw costs as much as all strips together, once per scene, in the first frame that needs the map, and once more per jump of the time. After that, clouds that keep changing shape cost at least one strip in every frame. The map's texels are tens of metres wide. That suits the soft edge of a cloud's shadow, but fine wisps cast none. Neighbouring strips can be a fraction of a second apart, which the slow change of the clouds hides.

The lookup knows where the clouds begin, not where they end. Shadows therefore fade out over a fixed height above the underside, so a peak inside the layer gets too little shade.

All clouds of a sky share one repeat distance, so a cloud texture with another repeat needs a new common one. A repeat shows from very high cameras only.

The clouds shade the haze as well. The volumetric fog near the camera takes the lookup at every step. The [distance fog](../../Assets/Shaders/glsl/fragmentatoms/BRDF.frag) has one authored colour, so a fixed share of it counts as sunlight and dims with a few lookups along the view ray. The same lookups shade the sunlight that this fog scatters behind the end of the volumetric march, with the phase function of the march, so that the two join. The sky and the far edge of the water keep their own haze colours. The flat [ambient light](../../Assets/Shaders/glsl/fragmentatoms/IBL.frag) stands for sky light and bounced light together, so a fixed share of it dims too. On open ground this takes away some sky light as well, because terrain and grass take only a small share of the captured sky light. The captured sky light keeps its sky, but its [ground](0056-sky-light-ground.md) loses the light that the clouds keep from it. Any shader that works out sunlight without the shared [lighting code](../../Assets/Shaders/glsl/fragmentatoms/lightingCalc.frag) must apply the [lookup](../../Assets/Shaders/glsl/fragmentatoms/cloudShadow.frag) itself. The shadows are off when shadow mapping is off. See the [sky tests](../../Source/UnitTests/Test-Engine/SkyTests.cpp).
