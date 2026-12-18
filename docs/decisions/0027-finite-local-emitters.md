# 0027 · Finite local emitters

<!-- Copyright (c) 2026 DIVIDE-Studio -->

Adopted.

## Decision

A one-sided rectangle is a shape of the [point light component](../../Source/ECS/Components/Headers/PointLightComponent.h). Its axes follow the node's rotation. Width and height are world lengths, independent of transform scale. The influence range is measured from the centre, keeping the same conservative sphere for scene and cluster culling. Radiance is per unit projected area in linear HDR, so increasing area increases power.

The light owns direct illumination. A matching visible panel is optional geometry, with no additional punctual source. Future indirect lighting must count the first bounce once and exclude duplicate injection from the panel.

## Trade-offs

Integrate the [material BRDF](../../assets/shaders/glsl/fragmentatoms/lightingCalc.frag) at a bounded number of positions. This preserves material conventions without fitted linearly transformed cosine tables or new bindings, at the cost of undersampling very narrow specular lobes.

Reuse the [local shadow maps](../../Source/Rendering/Lighting/ShadowMapping/) and their radial moments. Filtering a single central projection keeps the existing shadow budget and permits cheap hard shadows. Treat variation within the precision of the stored moments as a single depth. This keeps thin contacts dark without increasing map storage, but can merge closely spaced depths at an edge. Preserve the measured variance for grazing receivers and explicitly blurred spot maps, where a single sample can cover a wide range of depths. Those contacts can still leak light.

Keep the spotlight shadow camera aligned with the light’s full world rotation. The sampling axes stay continuous through vertical directions. Spinning a circular spot about its beam also turns the filter, which can shift the grain on a stationary receiver. Anchor the filter pattern in world space and adapt its scale to the projected pixel footprint. This reduces shimmer on static receivers without a history buffer, but moving objects travel through the pattern. A grazing rectangle can still light a face when the centre projection is edge-on. Limit the normal offset towards the visible side to one shadow texel to keep contact detail. Two-sided receivers can therefore differ between opposing views. A central projection cannot resolve every blocker in a wide penumbra.

Where blockers overlap, the shadow map can hide a wall close to the receiver behind one closer to the light. In the perspective main view, check potentially lit samples inside a shadow against a nearby visible caster. Keep its view depth with the prepass normal so both describe the same surface. At a contact, use the wider blocker estimate to search for the visible wall while retaining the narrow estimate for the penumbra. Partially lit receivers also pay for the search. Only a confirmed close surface can extend the correction into the lit half of a penumbra. Widely spaced probes can miss low walls. Limit this to opaque geometry eligible for both local shadow passes. This avoids another shadow layer, but costs extra lookups and depends on the camera. Thin, hidden and off-screen walls can still leak. Reconstruct the sampled surface at its texel centre and judge the crossing along the light ray. Fade the correction when the wall turns edge-on to the camera. This trades residual leakage at extreme angles for a smoother transition without storing frame history. Strong normal maps and mixed or steeply sloped MSAA samples can also prevent a reliable surface match. Unrelated foreground surfaces can darken a penumbra. Other views and explicitly blurred spot maps keep the shadow-map estimate.
