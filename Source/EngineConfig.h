/*
   Copyright (c) 2026 DIVIDE-Studio
   Copyright (c) 2009-2026 Ionut Cava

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
#ifndef DVD_CONFIG_H_
#define DVD_CONFIG_H_

#include "EngineMetadata.h"
#include "Platform/Headers/PlatformDataTypes.h"

namespace Divide {
namespace Config {

namespace Build {
    // Set IS_SHIPPING_BUILD to true to disable non-required functionality for shipped games: editors, debug code, etc
    constexpr bool IS_SHIPPING_BUILD = false;

#if defined(_DEBUG)
    constexpr bool IS_DEBUG_BUILD   = true;

    constexpr bool IS_PROFILE_BUILD = false;
    constexpr bool IS_RELEASE_BUILD = false;
#elif defined(_PROFILE)
    constexpr bool IS_PROFILE_BUILD = true;

    constexpr bool IS_DEBUG_BUILD   = false;
    constexpr bool IS_RELEASE_BUILD = false;
#else
    constexpr bool IS_RELEASE_BUILD = true;

    constexpr bool IS_DEBUG_BUILD   = false;
    constexpr bool IS_PROFILE_BUILD = false;
#endif

#if defined(_START_IN_EDITOR)
    constexpr bool IS_EDITOR_BUILD = true;
    constexpr bool ENABLE_EDITOR = true;
#else //_START_IN_EDITOR
    constexpr bool IS_EDITOR_BUILD = false;
    constexpr bool ENABLE_EDITOR = !IS_SHIPPING_BUILD;
#endif //_START_IN_EDITOR

    static_assert( !IS_SHIPPING_BUILD || IS_RELEASE_BUILD, "A shipping build must be a release build!" );

} //namespace Build

namespace Assert {
    /// Log assert fails messages to the error log file
    constexpr bool LOG_ASSERTS = !Build::IS_RELEASE_BUILD;

    /// Popup a GUI Message Box on asserts;
    constexpr bool SHOW_MESSAGE_BOX = LOG_ASSERTS;

    /// Do not call the platform "assert" function in order to continue application execution
    /// In a debug build we break the debugger and log all these failures (loudly)
    constexpr bool CONTINUE_ON_ASSERT = Build::IS_DEBUG_BUILD;
} // namespace Assert

namespace Depth
{
    constexpr bool REVERSE_Z = true;
} // namespace Depth

namespace Profile
{
    /// How many profiling timers are we allowed to use in our applications. We allocate them upfront, so a max limit is needed
    constexpr unsigned short MAX_PROFILE_TIMERS = 1 << 10;
    /// Frames the main thread timing summaries cover
    constexpr U32 MAIN_THREAD_HISTORY_FRAMES = 256u;
    /// Frames whose input time is remembered until their GPU timestamps are read. Must exceed the frames that takes on every render API.
    constexpr U32 INPUT_AGE_TRACKED_FRAMES = 8u;
} // namespace Profile

namespace Vulkan
{
    struct ValidationAdvisory
    {
        const char* _messageID;
        const char* _message;
    };

    inline constexpr ValidationAdvisory VALIDATION_ADVISORY_EXCLUSIONS[] = {
        {
            "BestPractices-specialuse-extension",
            "vkCreateDevice(): Attempting to enable extension VK_EXT_custom_border_color, "
            "but this extension is intended to support D3D emulation layers, and applications ported from D3D, "
            "by adding functionality specific to D3D and it is strongly recommended that it be otherwise avoided."
        },
        {
            "BestPractices-specialuse-extension",
            "vkCreateDevice(): Attempting to enable extension VK_EXT_custom_border_color, "
            "but this extension is intended to support OpenGL and/or OpenGL ES emulation layers, "
            "and applications ported from those APIs, by adding functionality specific to those APIs "
            "and it is strongly recommended that it be otherwise avoided."
        }
    };

    /// A larger pipeline cache file is discarded at startup, so entries for shaders that no longer exist cannot accumulate without bound
    constexpr size_t MAX_PIPELINE_CACHE_FILE_BYTES = 128u * 1024u * 1024u;
    /// Newly compiled pipelines reach the cache file once no other pipeline has been compiled for this long...
    constexpr U64 PIPELINE_CACHE_SAVE_QUIET_US = 2'000'000u;
    /// ...or, while pipelines keep arriving, once the oldest unsaved one has waited this long
    constexpr U64 PIPELINE_CACHE_SAVE_MAX_DELAY_US = 20'000'000u;
    /// Extra space for pipelines that other threads add while the cache is being read. AMD drivers return nothing at all when the data does not fit
    constexpr size_t PIPELINE_CACHE_READ_HEADROOM_BYTES = 4u * 1024u * 1024u;
    /// Copy the initial contents of new textures and buffers on a separate transfer queue when the device has one.
    /// Off keeps every upload on the graphics queue, as on devices without one (decision 0035).
    constexpr bool TRANSFER_QUEUE_UPLOADS = true;

    /// vkEnumeratePhysicalDevices returns VK_INCOMPLETE when an adapter appears between its count and data queries.
    /// Device creation fails after this many incomplete attempts in a row.
    inline constexpr unsigned char PHYSICAL_DEVICE_ENUMERATION_ATTEMPTS = 4u;

    /// Pre-allocated pool capacity for graphics pipelines built off the render thread behind the splash.
    /// Extra concurrent builds fall back to building synchronously on the render thread.
    constexpr U16 MAX_PENDING_PIPELINE_BUILDS = 512u;
    /// Inline capacity for shader modules retired while worker pipeline builds are in flight.
    constexpr size_t MAX_RETIRED_SHADER_MODULES = 256u;
    /// A device-local, host-visible heap smaller than this fraction of the largest device-local heap is a BAR window
    /// (no resizable BAR), so large buffers skip it and use device-local memory filled through staging instead
    constexpr size_t SMALL_BAR_HEAP_DIVISOR = 2u;
    /// With a small BAR window, buffers larger than the window divided by this go straight to device-local memory
    constexpr size_t SMALL_BAR_MAX_ALLOCATION_DIVISOR = 8u;
} // namespace Vulkan

namespace OpenGL
{
    /// Render thread time per frame spent handing loaded programs to the driver's parallel compiler threads
    constexpr U64 EARLY_COMPILE_BUDGET_US = 2'000u;
    /// Fixed queue capacity for loaded programs waiting for early shader submission
    constexpr size_t EARLY_COMPILE_QUEUE_CAPACITY = 2048u;
    /// Freed buffer blocks each OpenGL allocator can hold for the GPU before the list that tracks them has to grow
    constexpr size_t RETIRED_BLOCK_RESERVE = 256u;
} // namespace OpenGL

namespace Shaders
{
    constexpr size_t MAX_ACTIVE_GL_PRELINKS = 4u; ///< Debug view programs that the OpenGL driver links at once
    /// Shader cache variant folders kept per build type and backend: the one in use plus the most recently used others
    constexpr size_t MAX_CACHE_VARIANTS = 4u;
    /// A folder used more recently than this is never pruned, so another running instance keeps the folder it is using
    constexpr U64 CACHE_VARIANT_GRACE_HOURS = 24u;
    /// Largest uniform buffer offset alignment any supported device may report: Vulkan caps minUniformBufferOffsetAlignment
    /// at 256 bytes, and OpenGL drivers report up to 256 (NVIDIA does). Pad single-element constant buffers to a multiple of it.
    constexpr size_t MAX_UNIFORM_BUFFER_OFFSET_ALIGNMENT = 256u;
} // namespace Shaders

namespace Physics
{
    constexpr U32 MAX_TERRAIN_HEIGHTFIELD_SIDE = 2048u;
    constexpr U32 MAX_TERRAIN_WIREFRAME_SIDE = 128u;
    constexpr U32 TERRAIN_HEIGHTFIELD_BLOCK_SIZE = 4u;
    constexpr U32 TERRAIN_HEIGHTFIELD_SAMPLE_BITS = 16u;
    constexpr F32 TERRAIN_HEIGHTFIELD_GRID_TOLERANCE = 0.001f;
    constexpr U32 DEFAULT_CAPACITY = 4096u;
    constexpr U32 MIN_CAPACITY = 1u;
    constexpr U32 MAX_CAPACITY = 1u << 20;
    /// Smallest scratch memory for a physics step; larger capacities raise it
    constexpr U32 MIN_STEP_SCRATCH_MIB = 10u;
    /// Added on top of what the configured capacities need, for joints, characters and queued body pairs
    constexpr U32 STEP_SCRATCH_HEADROOM_MIB = 4u;

    /// Per-scene simulation settings (scene XML `<physics>`); the Kernel fixed tick is not affected
    constexpr U32 DEFAULT_COLLISION_STEPS_PER_SECOND = 60u;
    constexpr U32 MIN_COLLISION_STEPS_PER_SECOND = 1u;
    constexpr U32 MAX_COLLISION_STEPS_PER_SECOND = 480u;

    constexpr U32 DEFAULT_VELOCITY_STEPS = 10u;
    constexpr U32 MIN_VELOCITY_STEPS = 2u;
    constexpr U32 MAX_VELOCITY_STEPS = 128u;

    constexpr U32 DEFAULT_POSITION_STEPS = 2u;
    constexpr U32 MIN_POSITION_STEPS = 1u;
    constexpr U32 MAX_POSITION_STEPS = 64u;

    /// Water buoyancy volumes (per WaterPlane). Buoyancy is Jolt's factor: 1 = neutral, < 1 sinks, > 1 floats
    constexpr F32 DEFAULT_FLUID_BUOYANCY = 1.1f;
    constexpr F32 MAX_FLUID_BUOYANCY = 2.f;
    constexpr F32 DEFAULT_FLUID_LINEAR_DRAG = 0.5f;
    constexpr F32 DEFAULT_FLUID_ANGULAR_DRAG = 0.01f;
    constexpr F32 MAX_FLUID_DRAG = 10.f;

    /// Character controller tuning (CharacterControllerComponent); lengths in metres, slope in degrees
    constexpr F32 DEFAULT_CHARACTER_RADIUS = 0.3f;
    constexpr F32 MIN_CHARACTER_RADIUS = 0.05f;
    constexpr F32 MAX_CHARACTER_RADIUS = 5.f;
    constexpr F32 DEFAULT_CHARACTER_HEIGHT = 1.8f;
    constexpr F32 MIN_CHARACTER_HEIGHT = 0.1f;
    constexpr F32 MAX_CHARACTER_HEIGHT = 10.f;
    constexpr F32 DEFAULT_CHARACTER_MAX_SLOPE_DEGREES = 50.f;
    constexpr F32 MAX_CHARACTER_MAX_SLOPE_DEGREES = 89.f;
    constexpr F32 DEFAULT_CHARACTER_STEP_HEIGHT = 0.4f;
    constexpr F32 MAX_CHARACTER_STEP_HEIGHT = 2.f;
    constexpr F32 DEFAULT_CHARACTER_FLOOR_STICK_DISTANCE = 0.5f;
    constexpr F32 MAX_CHARACTER_FLOOR_STICK_DISTANCE = 2.f;
    constexpr F32 DEFAULT_CHARACTER_GRAVITY_SCALE = 1.f;
    constexpr F32 MAX_CHARACTER_GRAVITY_SCALE = 10.f;
    constexpr F32 DEFAULT_CHARACTER_MASS = 70.f;
    constexpr F32 MIN_CHARACTER_MASS = 1.f;
    constexpr F32 MAX_CHARACTER_MASS = 10000.f;
    constexpr F32 DEFAULT_CHARACTER_PUSH_STRENGTH = 100.f;
    constexpr F32 MAX_CHARACTER_PUSH_STRENGTH = 100000.f;
    /// Inner body size relative to the character shape
    constexpr F32 CHARACTER_INNER_BODY_FRACTION = 0.9f;
    /// Vertical speed relative to the ground above which a grounded character counts as moving away from it (m/s)
    constexpr F32 CHARACTER_LEAVE_GROUND_SPEED = 0.1f;
    /// Nodes one character can be told to pass through
    constexpr U8 MAX_CHARACTER_IGNORED_NODES = 8u;
    /// Collision shapes a character keeps ready, so switching between a few heights does not allocate
    constexpr U8 CHARACTER_SHAPE_CACHE_SIZE = 4u;
    /// Room for contacts in a saved character state: about nine touching surfaces. More are counted and logged, not saved.
    constexpr size_t CHARACTER_STATE_CONTACT_BYTES = 768u;

    /// Jointed part sets (PhysicsRagdoll); lengths in metres, torque in N*m
    constexpr U32 MAX_RAGDOLL_PARTS = 64u;
    constexpr F32 MIN_RAGDOLL_HALF_EXTENT = 0.005f;
    /// Largest half extent or offset of a part
    constexpr F32 MAX_RAGDOLL_LENGTH = 100.f;
    constexpr F32 MIN_RAGDOLL_PART_MASS = 0.001f;
    constexpr F32 MAX_RAGDOLL_PART_MASS = 100000.f;
    constexpr F32 MAX_RAGDOLL_JOINT_FRICTION = 1000000.f;
    constexpr F32 MAX_RAGDOLL_DAMPING = 1000.f;
    /// Largest position (m), velocity (m/s) or impulse (N*s) a ragdoll starts with, per axis
    constexpr F32 MAX_RAGDOLL_START_VALUE = 1000000.f;
    /// More than the scene default, so joints close again within a few ticks of a hard hit
    constexpr U32 RAGDOLL_POSITION_STEPS = 5u;
    constexpr F32 DEFAULT_RAGDOLL_JOINT_FRICTION = 2.f;
    constexpr F32 DEFAULT_RAGDOLL_LINEAR_DAMPING = 0.05f;
    constexpr F32 DEFAULT_RAGDOLL_ANGULAR_DAMPING = 0.2f;

    /// Play-mode physics tools (editor builds): one drag slot per local player
    constexpr U8 PLAY_TOOL_MAX_DRAGS = 4u;
    constexpr F32 PLAY_TOOL_SPRING_FREQUENCY_HZ = 4.f;
    /// Largest change of the grab point's velocity per second a spring drag applies (m/s²)
    constexpr F32 PLAY_TOOL_MAX_ACCELERATION = 200.f;
    /// Fraction of a held body's angular velocity removed per second
    constexpr F32 PLAY_TOOL_ANGULAR_DAMPING = 2.f;
    constexpr F32 PLAY_TOOL_MAX_CARRY_SPEED = 40.f;
    constexpr F32 PLAY_TOOL_MIN_HOLD_DISTANCE = 0.5f;
    constexpr F32 PLAY_TOOL_MAX_HOLD_DISTANCE = 200.f;
    constexpr F32 PLAY_TOOL_HOLD_DISTANCE_STEP = 1.1f;
    constexpr F32 PLAY_TOOL_DEFAULT_IMPULSE = 50.f;
    constexpr F32 PLAY_TOOL_MIN_IMPULSE = 1.f;
    constexpr F32 PLAY_TOOL_MAX_IMPULSE = 100000.f;
    constexpr F32 PLAY_TOOL_IMPULSE_STEP = 1.25f;
    constexpr F32 PLAY_TOOL_SPAWN_BOX_SIZE = 0.5f;
    constexpr F32 PLAY_TOOL_SPAWN_BALL_RADIUS = 0.25f;
    constexpr F32 PLAY_TOOL_SPAWN_SPEED = 15.f;
    /// Distance from the camera a thrown spawn starts at
    constexpr F32 PLAY_TOOL_SPAWN_DISTANCE = 2.f;
    /// Distance along the cursor ray a spawn is placed at, paused, when the ray hits nothing
    constexpr F32 PLAY_TOOL_PLACE_DISTANCE = 10.f;
    constexpr U32 PLAY_TOOL_MAX_SPAWNED_NODES = 2048u;
    /// Fixed steps a spawned node may wait for its body before the tool stops trying to launch it
    constexpr U8 PLAY_TOOL_MAX_LAUNCH_ATTEMPTS = 60u;
    /// Frames a spawned node may wait for its body before it stops holding a slot of the physics world's capacity
    constexpr U8 PLAY_TOOL_MAX_BODY_WAIT_FRAMES = 4u;
    constexpr F32 PLAY_TOOL_GRENADE_RADIUS = 0.15f;
    constexpr F32 PLAY_TOOL_GRENADE_FUSE_SECONDS = 3.f;
    constexpr F32 PLAY_TOOL_EXPLOSION_RADIUS = 8.f;
    /// Impulse at the centre of an explosion; falls off linearly to 0 at the radius (N*s)
    constexpr F32 PLAY_TOOL_EXPLOSION_IMPULSE = 20000.f;
    /// Largest speed change an explosion gives one body or character (m/s)
    constexpr F32 PLAY_TOOL_EXPLOSION_MAX_SPEED_CHANGE = 40.f;
} // namespace Physics

namespace Selection
{
    /// Rays cast per rectangle-pick candidate: the centre of its projected bounds plus four inset corners
    constexpr U8 RECT_SAMPLES_PER_CANDIDATE = 5u;
    /// Candidates a rectangle pick tests before it stops looking for more
    constexpr U32 MAX_RECT_CANDIDATES = 1024u;
    /// Fraction of the sampled screen box the corner samples move toward its centre, so they land on the object
    constexpr F32 RECT_SAMPLE_CORNER_INSET = 0.15f;
    /// Presents between two selection [PerfMetrics] lines
    constexpr U32 PERF_LOG_INTERVAL_PRESENTS = 64u;
} // namespace Selection

namespace Particles
{
    constexpr U32 MAX_AUTHORED_CAPACITY = 32768u;
    constexpr F32 MAX_AUTHORED_RATE = 1000000.f;
    constexpr U32 PERF_LOG_INTERVAL_PRESENTS = 15u;
    /// Suffixes tried before giving up on finding a free emitter resource name
    constexpr U32 MAX_EMITTER_NAME_PROBES = 4096u;
    /// Largest authored soft-particle fade distance, in world units
    constexpr F32 MAX_SOFT_DISTANCE = 100.f;
    /// Tallest authored flame volume, in world units
    constexpr F32 MAX_FLAME_HEIGHT = 100.f;
    /// Longest authored exposure of a velocity streak, in seconds
    constexpr F32 MAX_VELOCITY_SHUTTER = 0.1f;
    /// Largest authored emission and local light gain. A brighter opaque layer can overflow FP16 at the maximum OIT weight.
    /// Matches MAX_PARTICLE_GAIN in particles.glsl
    constexpr F32 MAX_GAIN = 128.f;
} // namespace Particles

namespace Decals
{
    /// Instance slots in the decal record buffer, authored and transient together
    constexpr U32 MAX_ACTIVE_DECALS = 4096u;
    /// Slots at the end of the record buffer reserved for the runtime-spawned ring
    constexpr U32 MAX_TRANSIENT_DECALS = 1024u;
    constexpr U32 MAX_SPAWN_REQUESTERS = 16u;
    constexpr U32 MAX_SPAWNS_PER_REQUESTER = 64u;
    /// Visible-list capacity of one view
    constexpr U32 MAX_VISIBLE_DECALS_PER_VIEW = 1024u;
    /// Upper bound of the per-cluster decal slice
    constexpr U32 MAX_DECALS_PER_CLUSTER = 32u;
    /// One candidate word per row and per column, one bit per retained decal.
    constexpr U32 SUBTILES_PER_AXIS = 8u;
    static_assert( MAX_DECALS_PER_CLUSTER <= 32u );
    /// Visible decals loaded into shared memory per step of the decal cull
    constexpr U32 CULL_BATCH_SIZE = 128u;
    /// Entries in the definitions table that follows the records
    constexpr U32 MAX_DECAL_DEFINITIONS = 256u;
    constexpr U32 PERF_LOG_INTERVAL_PRESENTS = 15u;
    /// Decal layers a definition projects onto and a material accepts unless set otherwise. There are 8 layers.
    constexpr U8 DEFAULT_LAYER_MASK = 1u;
    constexpr U8 VEGETATION_LAYER_MASK = 2u; // trunks and rocks, unless their material sets one
    /// Layer width and height of the colour, normal and surface arrays. Every source image is resized to its array's size.
    constexpr U16 COLOUR_ARRAY_SIZE = 1024u;
    constexpr U16 NORMAL_ARRAY_SIZE = 1024u;
    constexpr U16 SURFACE_ARRAY_SIZE = 512u;
    /// Layers per texture array. Layer 255 is reserved for "no layer".
    constexpr U16 MAX_ARRAY_LAYERS = 255u;
    /// Bounds of each axis of an authored decal's size in metres, before the node's scale
    constexpr F32 MIN_AUTHORED_SIZE = 0.001f;
    constexpr F32 MAX_AUTHORED_SIZE = 1000.f;

    static_assert(MAX_TRANSIENT_DECALS < MAX_ACTIVE_DECALS);
    static_assert(MAX_DECAL_DEFINITIONS <= 65536u, "Records store the definition index in 16 bits");
} // namespace Decals

namespace HeatHaze
{
    constexpr U32 MAX_VISIBLE_VOLUMES = 16u; ///< per view, the nearest first; each costs a ray test on every pixel
    constexpr F32 MIN_VISIBLE_SHIFT_PIXELS = 0.25f; ///< volumes that shift the picture by less are not drawn
    constexpr F32 MIN_SHIFT_DISTANCE = 1.f; ///< metres; closer volumes shift as if this far away. Matches heatHaze.glsl
    /// Bounds of the authored values: metres, metres per second and a fraction
    constexpr F32 MIN_SIZE = 0.01f;
    constexpr F32 MAX_SIZE = 1000.f;
    constexpr F32 MAX_STRENGTH = 0.5f;
    constexpr F32 MAX_SPEED = 20.f;
    constexpr F32 MIN_RIPPLE_SIZE = 0.01f;
    constexpr F32 MAX_RIPPLE_SIZE = 10.f;
    constexpr F32 MIN_EDGE_SOFTNESS = 0.05f;
} // namespace HeatHaze

namespace Navigation
{
    /// Geometry capture with more vertices than this is spread over the high-priority task pool
    constexpr U32 PARALLEL_GEOMETRY_VERTEX_THRESHOLD = 32u * 1024u;
    /// Vertices or triangles processed per task when capturing geometry in parallel
    constexpr U32 GEOMETRY_PARTITION_SIZE = 8u * 1024u;
    /// LZ4 HC level for baked tile cache layers. Decoding speed does not depend on it; higher levels bake slower and store less
    constexpr I32 TILE_CACHE_LZ4HC_LEVEL = 9;
    constexpr F32 BLOCKED_VOLUME_MARGIN = 0.01f; ///< cells; ground this close to the top or bottom is level with it
    constexpr F32 WADING_DEPTH_FRACTION = 0.5f; ///< of the agent's height, when the scene sets no wading depth
} // namespace Navigation

namespace TextureCache
{
    /// Bump when cached texture data changes encoding or must be regenerated
    constexpr U32 VERSION = 5u;
    /// Part of every texture cache key. Bump when the cook of every texture changes, for example its channel layout
    constexpr U32 PROFILE_VERSION = 3u;
    /// Blocks encoded between two checks of CompressionSettings::_stop, so a cancelled conversion stops within a fraction of a second
    constexpr U32 ENCODE_BATCH_BLOCKS = 4096u;
} // namespace TextureCache

namespace SourceIndex
{
    /// Bump when the source index file layout changes
    constexpr U32 VERSION = 2u;
    /// New index entries recorded before the index is written back to disk; it is also written at shutdown
    constexpr U32 FLUSH_INTERVAL = 64u;
    /// A file written less than this many seconds before it is hashed is hashed again on every lookup: an edit within the
    /// file system's timestamp resolution that keeps the size would otherwise reuse the old hash
    constexpr I64 RACY_WINDOW_SECONDS = 2;
    /// A saved index larger than this is ignored and rebuilt; each entry costs a path plus 26 bytes, so this holds far more
    /// source files than any project ships
    constexpr U64 MAX_INDEX_FILE_BYTES = 64ull * 1024u * 1024u;
} // namespace SourceIndex

namespace Font
{
    /// Edge in texels of the square fontstash glyph atlas at start-up (one byte of coverage per texel)
    constexpr I32 ATLAS_INITIAL_SIZE = 512;
    /// The atlas doubles, at the start of a frame, until its edge reaches this value (4 MiB of CPU and GPU memory)
    constexpr I32 ATLAS_MAX_SIZE = 2048;
    static_assert(ATLAS_INITIAL_SIZE <= ATLAS_MAX_SIZE, "The glyph atlas cannot start larger than its maximum size");
    /// Each flushed text line takes one slot of FONS_VERTEX_COUNT vertices (20 bytes each) in the vertex buffer; the buffer is ringed per frame in flight
    constexpr U32 VERTEX_SLOTS_INITIAL = 64u;
    /// A frame that runs out of slots drops its remaining lines and the buffer doubles, up to this many slots, at the start of the next frame
    constexpr U32 VERTEX_SLOTS_MAX = 1024u;
} // namespace Font

namespace Terrain
{
    /// Heightfields with more vertices than this generate their triangles on the high-priority task pool
    constexpr U32 PARALLEL_TRIANGLE_VERTEX_THRESHOLD = 32u * 1024u;
    /// Approximate vertices covered by each task when generating triangles in parallel
    constexpr U32 TRIANGLE_PARTITION_VERTICES = 8u * 1024u;
    /// Texels per side of a terrain's ground colour map (RGBA8, 1 MiB at 512)
    constexpr U16 GROUND_COLOUR_MAP_SIZE = 512u;
    /// Texels per side of the coverage map handed to a terrain's coverage tint (R8, 256 KiB at 512)
    constexpr U16 COVERAGE_TINT_MAP_SIZE = 512u;
    /// Texels per side of a terrain's environment fields (F32, 1 MiB each at 512). They exist only while vegetation
    /// placement reads them.
    constexpr U16 ENVIRONMENT_FIELD_SIZE = 512u;
    constexpr U16 LAYER_MAP_SIZE = 1024u; // texels per side
    /// Times a layer's texture repeats along each side of a terrain at a tile factor of one, whatever its resolution
    constexpr U16 TEXTURE_TILE_REPEATS = 512u;
    /// Smallest patch of a terrain's ground variation, in metres
    constexpr F32 GROUND_VARIATION_MIN_PATCH_SIZE = 1.f;
    /// Fewest height samples along each side of a terrain made in the editor
    constexpr U16 MIN_SIDE       = 64u;
    constexpr U8  MAX_BLEND_MAPS = 8u;
    /// Pixels along each side of a ground material's images, one for each texture quality
    inline constexpr U16 GROUND_IMAGE_SIDES[] = { 512u, 1024u, 4096u };
} // namespace Terrain

namespace Vegetation
{
    /// Furthest a terrain's grass placement may move a clump from its pattern point along each ground axis, in metres
    constexpr F32 GRASS_MAX_JITTER = 4.f;
    /// Smallest size in metres of the patches of taller grass
    constexpr F32 GRASS_MIN_PATCH_SIZE = 0.5f;
    /// Most a patch may grow above its billboard's scale, as a share of that scale
    constexpr F32 GRASS_MAX_PATCH_VARIATION = 0.6f;
    /// Most a clump may differ from its patch, as a share of its scale
    constexpr F32 GRASS_MAX_CLUMP_VARIATION = 0.3f;
    /// Furthest a clump may lean off the ground's normal, in degrees
    constexpr F32 GRASS_MAX_LEAN_DEGREES = 30.f;
    /// Bounds of a terrain's grass density: clumps for each point of the default placement pattern. Instance buffers
    /// and placement caches grow with it (48 bytes a clump).
    constexpr F32 GRASS_MIN_DENSITY = 0.25f;
    constexpr F32 GRASS_MAX_DENSITY = 4.f;
    /// The scale a density map alone gives a clump or a tree, as a multiple of its billboard's, card's or mesh's scale
    constexpr F32 GRASS_MIN_DENSITY_SCALE = 0.75f;
    constexpr F32 GRASS_MAX_DENSITY_SCALE = 1.25f;
    /// Noise salts of the taller-grass patches and their finer detail. No clutter card's patches use them.
    constexpr U32 GRASS_PATCH_SALT = 101u;
    constexpr U32 GRASS_PATCH_DETAIL_SALT = 102u;
    /// Sets the draws of a terrain's grass placement rules apart from the draws that lay a clump out
    constexpr U64 GRASS_RULE_SALT = 0x6A09E667F3BCC909ull;
    /// Sets the draws that thin trees across a forest's edge apart from the draws that lay a tree out
    constexpr U64 FOREST_RULE_SALT = 0xBB67AE8584CAA73Bull;
    /// Steepest ground, in degrees, that grows a tree of a mesh whose habitat no rule describes
    constexpr F32 TREE_SLOPE_LIMIT_DEGREES = 10.f;
    /// Largest a rule lets a tree grow, as a multiple of its mesh's scale. A chunk's bounds are padded for it.
    constexpr F32 TREE_MAX_SIZE = 1.25f;
    /// The least two trunks of a terrain with placement rules keep between them, in metres, whatever their crowns ask
    constexpr F32 TREE_MIN_TRUNK_SPACING = 2.f;
    /// How far a tree lattice candidate can move across its cell. Short of the whole cell, so rounding never moves it
    /// into the next one.
    constexpr F32 TREE_JITTER_SHARE = 0.999f;
    /// How far trees on the same ground differ: the largest share a tree falls short of the size its ground allows
    constexpr F32 TREE_SIZE_VARIATION = 0.35f;
    /// How far full clumping swings a mesh's weight either way, in powers of two
    constexpr F32 TREE_CLUMP_OCTAVES = 16.f;
    /// Set the draws of a lattice cell apart: where its candidate stands and how it ranks, which mesh it grows, how
    /// large and which way it faces
    constexpr U64 TREE_LATTICE_SALT = 0x3C6EF372FE94F82Bull;
    constexpr U64 TREE_SPECIES_RULE_SALT = 0xA54FF53A5F1D36F1ull;
    constexpr U64 TREE_SIZE_RULE_SALT = 0x510E527FADE682D1ull;
    constexpr U64 TREE_SPIN_SALT = 0x9B05688C2B3E6C1Full;
    /// Sets the draws that decide whether a lattice cell grows any undergrowth apart from its other draws
    constexpr U64 UNDERGROWTH_RULE_SALT = 0x1F83D9ABFB41BD6Bull;
    /// Sets a terrain's undergrowth lattice apart from its tree lattice
    constexpr U32 UNDERGROWTH_LATTICE_SALT = 0x5BE0CD19u;
    /// Metres of ground undergrowth leaves free between itself and the middle of a trunk
    constexpr F32 UNDERGROWTH_TRUNK_CLEARANCE = 1.f;
    /// Noise salt of the first tree mesh's clumps. The meshes after it take the salts that follow.
    constexpr U32 TREE_CLUMP_SALT = 301u;
    /// Noise salts of a forest's wandering edge and of its clearings. No clutter card's patches use them.
    constexpr U32 FOREST_WOBBLE_SALT = 201u;
    constexpr U32 FOREST_CLEARING_SALT = 202u;
    /// Size of the patches' finer detail as a share of the patch size
    constexpr F32 GRASS_PATCH_DETAIL_SIZE = 0.37f;
    /// Bounds of a grass billboard's or clutter card's height scale: its cards' height as a multiple of what the
    /// clump's scale gives them
    constexpr F32 GRASS_MIN_HEIGHT_SCALE = 0.25f;
    constexpr F32 GRASS_MAX_HEIGHT_SCALE = 2.f;
    /// Cells along each side of a terrain's vegetation census, which keeps a 16-bit count per cell for every tree
    /// mesh and billboard layer
    constexpr U16 CENSUS_SIZE = 64u;
    /// The largest whole number an F32 terrain variable holds exactly, which bounds a terrain's placement seed
    constexpr U32 MAX_PLACEMENT_SEED = (1u << 24u) - 1u;
} // namespace Vegetation

namespace Animation
{
    /// Lowest clip sample rate, and the rate used when a clip's keys lie on no regular grid
    constexpr F32 MIN_SAMPLE_RATE_HZ = 30.f;
    /// Highest clip sample rate; denser key grids are divided down to this or below
    constexpr F32 MAX_SAMPLE_RATE_HZ = 60.f;
    /// Maximum bind-pose rotation perturbation for generated fixture characters
    constexpr F32 GREYBOX_BIND_JITTER_RADIANS = 0.08f;
    /// Half-width of generated fixture bones
    constexpr F32 GREYBOX_BONE_HALF_WIDTH = 0.04f;
    /// Maximum number of keys per generated greybox channel
    constexpr U32 MAX_GREYBOX_CLIP_KEY_COUNT = 1024u;
} // namespace Animation

namespace Blur
{
    /// GFXDevice::blurTarget reaches at most this many texels to each side of a pixel, whatever the content asks for
    constexpr I32 MAX_KERNEL_SIZE = 32;
} // namespace Blur

namespace Water
{
    /// Upper bound of the editor slider for the exponent of the water's sun highlight
    constexpr F32 MAX_SUN_HIGHLIGHT_EXPONENT = 255.f;
    /// Metres of scene the refraction pass keeps beyond the surface, so geometry at the waterline is never clipped
    constexpr F32 REFRACTION_CLIP_MARGIN = 0.5f;
    /// Upper bound of the editor slider for the foam band, in metres of water below the surface
    constexpr F32 MAX_FOAM_WIDTH = 5.f;
    constexpr F32 MAX_WAVE_HEIGHT_SCALE = 3.f; ///< Upper bound of the editor slider for the wave height
    /// Workgroup width and height of waterFoamEdge.glsl
    constexpr U32 FOAM_EDGE_GROUP_SIZE = 8u;
} // namespace Water

namespace Window
{
    /// Width, in window coordinates, of the resize grips along the edges of a borderless resizable window
    constexpr I32 CUSTOM_CHROME_RESIZE_BORDER = 6;
    /// Longest wait, in milliseconds, for a window event between two main loop iterations while the main window is minimised
    constexpr I32 MINIMIZED_EVENT_WAIT_MS = 50;
} // namespace Window

namespace Editor
{
    constexpr F32 GRID_AXIS_WIDTH = 2.f; ///< In pixels, on each side of the line
    constexpr F32 GRID_MIN_AXIS_WIDTH = 0.5f;
    constexpr F32 GRID_MAX_AXIS_WIDTH = 10.f;
    constexpr F32 GRID_SCALE = 1.f; ///< Lines per metre
    constexpr F32 GRID_MIN_LINE_SPACING = 0.1f;
    constexpr F32 GRID_MAX_LINE_SPACING = 10.f;
    constexpr F32 GIZMO_THICKNESS = 2.f; ///< 1 is ImGuizmo's own size
    constexpr F32 GIZMO_MIN_THICKNESS = 1.f;
    constexpr F32 GIZMO_MAX_THICKNESS = 4.f;
    /// A new node goes to the surface in view if it is within this distance, in metres
    constexpr F32 NEW_NODE_MAX_DISTANCE = 100.f;
    /// Distance from the camera, in metres, without such a surface
    constexpr F32 NEW_NODE_FREE_DISTANCE = 5.f;
    /// Height above the surface, in metres, for lights and other nodes without a shape
    constexpr F32 NEW_NODE_RAISED_HEIGHT = 2.f;
} // namespace Editor

namespace Camera
{
    /// Eye positions kept per local player for effects that react to recent camera motion. See CameraTrail.
    constexpr U8 TRAIL_SAMPLE_COUNT = 16u;
    /// Time between two stored eye positions. Count times interval is the history those effects can see.
    constexpr U64 TRAIL_SAMPLE_INTERVAL_US = 60'000u;
    /// A camera moving faster than this, in metres per second, between two recorded frames counts as a teleport and
    /// restarts its trail, so effects do not smear across the jump.
    constexpr F32 TRAIL_TELEPORT_SPEED = 300.f;
    /// Movement always allowed between two recorded frames, in metres, so very short frames do not read as teleports.
    constexpr F32 TRAIL_TELEPORT_MIN_DISTANCE = 2.f;
} // namespace Camera

namespace ColourGrading
{
    /// Limits of the colour grading controls. Resolved values are clamped to them and the editor sliders stop at them.
    constexpr F32 MIN_LIFT = -0.5f;
    constexpr F32 MAX_LIFT = 0.5f;
    constexpr F32 MIN_GAMMA = 0.2f;
    constexpr F32 MAX_GAMMA = 5.f;
    constexpr F32 MIN_GAIN = 0.f;
    constexpr F32 MAX_GAIN = 4.f;
    /// Temperature and tint run from minus this to plus this
    constexpr F32 MAX_WHITE_BALANCE = 1.f;
    /// The exposure offset runs from minus this to plus this, in stops
    constexpr F32 MAX_EXPOSURE_OFFSET = 5.f;
    constexpr F32 MIN_CONTRAST = 0.5f;
    constexpr F32 MAX_CONTRAST = 2.f;
    /// Saturation runs from zero (greyscale) to this
    constexpr F32 MAX_SATURATION = 2.f;
    /// Vibrance runs from minus this to plus this
    constexpr F32 MAX_VIBRANCE = 1.f;
} // namespace ColourGrading

namespace EditorPreview
{
    constexpr F32 ORBIT_DEGREES_PER_PIXEL = 0.25f;
    constexpr F32 ZOOM_STEP_PER_TICK      = 0.9f;
    constexpr F32 MATERIAL_SHAPE_RADIUS   = 1.1f;
    constexpr U8  RENDERS_PER_CHANGE      = 3u; ///< A changed material needs a frame to ask for its shader
    constexpr U8  FRAMES_KEPT_HIDDEN      = 120u; ///< A preview out of sight lets go of its GPU memory after these
    constexpr F32 MAX_MATERIAL_PIXELS     = 2'000'000.f; ///< Two targets with colour and depth then take about 32 MB
} // namespace EditorPreview

/// Speeds are in metres per second and distances in metres
namespace EditorCamera
{
    /// Turn of the camera for one pixel of mouse movement
    constexpr F32 DEGREES_PER_PIXEL = 0.17f;
    /// Straight up and down have no heading, so the camera stops just before them
    constexpr F32 MAX_PITCH_DEGREES = 89.f;
    /// Turn speed of the arrow keys and gamepad sticks, in degrees per second
    constexpr F32 KEY_TURN_SPEED = 90.f;
    constexpr F32 VERTICAL_FOV_DEGREES = 60.f;
    /// Direction a scene opens with
    constexpr F32 HOME_HEADING_DEGREES = -30.f;
    constexpr F32 HOME_PITCH_DEGREES = -30.f;
    /// The view a scene opens with leaves out objects that reach this many times further than the middle one, such as the ground
    constexpr F32 OVERVIEW_REACH_FACTOR = 5.f;
    /// Objects within this distance always count
    constexpr F32 MIN_OVERVIEW_REACH = 50.f;
    constexpr F32 MAX_OVERVIEW_RADIUS = 250.f;

    /// What the camera fields of the property window accept
    constexpr F32 MIN_ASPECT_RATIO         = 0.1f;
    constexpr F32 MAX_ASPECT_RATIO         = 10.f;
    constexpr F32 MIN_VERTICAL_FOV_DEGREES = 1.f;
    constexpr F32 MAX_VERTICAL_FOV_DEGREES = 179.f;
    constexpr F32 MAX_FAR_PLANE            = 1.0e9f;
    constexpr F32 MIN_CLIP_RANGE           = 0.01f; ///< Between the near and far plane

    constexpr F32 DEFAULT_SPEED = 8.f;
    constexpr F32 MIN_SPEED = 0.25f;
    constexpr F32 MAX_SPEED = 500.f;
    /// Speed change for one step of the wheel
    constexpr F32 SPEED_FACTOR = 1.2f;
    /// Speed change while Shift is held
    constexpr F32 FAST_FACTOR = 5.f;
    /// Time in which the camera covers most of a speed change
    constexpr F32 SMOOTHING_SECONDS = 0.06f;
    constexpr F32 SPEED_SHOWN_SECONDS = 1.5f;
    /// The bounds of nodes settle in the first simulation ticks after a scene has loaded
    constexpr F32 FRAME_SCENE_SECONDS = 0.5f;

    /// Change of the distance to what the camera looks at for one step of the wheel
    constexpr F32 ZOOM_FACTOR = 1.15f;
    constexpr F32 MIN_PIVOT_DISTANCE = 0.5f;
    /// Nodes smaller than this have no size of their own, such as lights and empty nodes
    constexpr F32 MIN_FRAMED_RADIUS = 0.01f;
    constexpr F32 DEFAULT_FRAMED_RADIUS = 3.f;
} // namespace EditorCamera

namespace AllocationTracking
{
    constexpr U32 SMOKE_WARMUP_PRESENTS = 60u;
    constexpr size_t TAG_TABLE_SIZE = 64u;
    constexpr size_t MAX_ALLOW_REASONS = 16u;
    constexpr U32 RECORD_VERSION = 1u;
} // namespace AllocationTracking

namespace SmokeCapture
{
    /// Frames a single smoke run may save with --smokeCaptureEvery / --smokeCaptureRange
    constexpr U32 MAX_FRAMES = 1000u;
    /// PNG bytes a smoke run may write for frame captures before skipping the rest
    constexpr U64 MAX_BYTES = 4ull * 1024u * 1024u * 1024u;
    constexpr size_t MAX_PENDING_FRAMES = 8u;
    constexpr size_t MAX_WRITER_THREADS = 8u;
    constexpr U32 FAILURE_DRAIN_TIMEOUT_MS = 4000u; ///< Must stay below the supervisor's 10 s limit for failure evidence
    /// Camera track time per counted present, in microseconds (1/60 s)
    constexpr U64 DEFAULT_CAMERA_STEP_US = 16667u;
    constexpr U64 MAX_CAMERA_STEP_US = 1000000u;
    constexpr size_t MAX_CAMERA_SCRIPT_BYTES = 64u * 1024u;
    constexpr size_t MAX_CAMERA_SCRIPT_KEYS = 1024u;
    constexpr size_t MAX_CAMERA_SCRIPT_PATH = 1024u;
    /// Presents per [PerfMetrics] sceneGraph line in perf mode
    constexpr U32 SCENE_GRAPH_STATS_INTERVAL_PRESENTS = 8u;
} // namespace SmokeCapture

namespace Input
{
    constexpr I16 AXIS_DEADZONE = 8000; ///< Sent with every joystick and gamepad axis event
} // namespace Input

namespace InputRecording
{
    constexpr size_t MAX_EVENTS = 65536u; ///< 3 MiB, allocated when recording starts
    constexpr size_t MAX_RELEASE_EVENTS = 256u + 8u; ///< One per key code and mouse button
    constexpr size_t MAX_EVENT_TEXT_BYTES = 192u; ///< One event's line at its widest plus the wait line before it
    /// A full recording, every event at its widest, stays below this
    constexpr size_t MAX_SCRIPT_BYTES = ( MAX_EVENTS + MAX_RELEASE_EVENTS + 64u ) * MAX_EVENT_TEXT_BYTES;
    constexpr size_t MAX_SCRIPT_OPS = 262144u; ///< After expanding repeat blocks and look moves
    /// Bounds expansion that adds no ops, such as empty repeat bodies
    constexpr size_t MAX_EXPANSION_STEPS = 4u * MAX_SCRIPT_OPS;
    constexpr size_t EXPANSION_BYTES_PER_STEP = 64u; ///< A long line in a repeat block costs a step for each of these
    constexpr size_t MAX_REPEAT_DEPTH = 8u;
    constexpr U32 MAX_REPEAT_COUNT = 10000u;
    constexpr U32 MAX_WAIT_SECONDS = 3600u;
    constexpr I32 MAX_WHEEL_TICKS = 2147483; ///< The amount in thousandths fits an I32
    constexpr I64 MAX_LOOK_COUNTS = 1'000'000; ///< Per 'look' line and axis
    constexpr U32 MAX_RECORDING_NAME_SUFFIX = 99u; ///< For recordings started in the same second
    constexpr const char* HOTKEY_KEY_NAME = "F9"; ///< SDL key name
    constexpr bool HOTKEY_NEEDS_CTRL = true;
    constexpr bool HOTKEY_NEEDS_SHIFT = true;
    constexpr bool HOTKEY_NEEDS_ALT = false;
} // namespace InputRecording

namespace Startup
{
    /// Consecutive frames the main window's drawable size must stay unchanged while the
    /// display stage records a real scene draw before the splash is dropped. A resize
    /// request alone is not proof the final size has settled (async swapchain/maximize),
    /// so the gate waits for a stable drawable size plus a scene draw.
    constexpr U8 SPLASH_REVEAL_STABLE_FRAMES = 2u;

    /// Time spent waiting synchronously during warmup before handing control back to the
    /// main loop. If the scene is still not ready, keep showing the splash and continue
    /// checking on subsequent frames instead of revealing a blank frame.
    constexpr U32 SPLASH_REVEAL_TIMEOUT_MS = 15000u;

    /// Consecutive scene frames with no skipped draw, no pipeline build in flight and no material waiting for its
    /// shader program before the splash is dropped. They also give content cached across frames time to draw again.
    /// When no other capture waits to be filtered, the sky light is captured on the second, filtered on the third while
    /// the first probe is captured, and that probe is filtered on the fifth.
    constexpr U32 SPLASH_REVEAL_SETTLE_FRAMES = 5u;

    /// The reveal stops waiting for shader and pipeline work this long after the splash appeared.
    /// Whatever is still missing is then built on the render thread.
    constexpr U32 SPLASH_REVEAL_WORK_CAP_MS = 60000u;

    /// While a scene loads on a loader thread, the main thread presents one splash frame per iteration.
    /// Iterations that finish early sleep up to this long, so a no-vsync swapchain does not spin a core that the loader needs.
    constexpr U32 LOADING_FRAME_TARGET_MS = 16u;

    /// The main thread presents a loading frame at least this often while a scene loads. A longer gap means a main-thread
    /// task callback or window event blocked the loop; the smoke harness reports it as SCENE_LOAD_PRESENTS overBudget.
    constexpr U32 LOADING_PRESENT_BUDGET_MS = 250u;

    /// Splash artwork, in the images folder. `SPLASH_STILL_RECT` describes its layout.
    constexpr char SPLASH_IMAGE_NAME[] = "divideSplash.jpg";
    /// The part of the splash artwork that the flame effect never moves (the title): centre x, centre y, half width and
    /// half height in image UVs, with v pointing up. The centre x is also the line between the two wings, so the
    /// rectangle is wider than the title, which sits slightly right of that line.
    constexpr F32 SPLASH_STILL_RECT[4] = { 0.5f, 0.525f, 0.36f, 0.12f };
    /// Scales the splash flame effect (tip sway, flame licks and burning pulse). 0 draws the image unchanged.
    constexpr F32 SPLASH_FLAME_STRENGTH = 1.f;
    /// The splash animation clock wraps after this many seconds so the shader's float time stays precise.
    constexpr U32 SPLASH_ANIMATION_WRAP_S = 600u;

    /// A scene frame may be presented once the drawable size has been stable for at least
    /// `stableFrames` consecutive frames and a real scene draw was submitted at that size.
    [[nodiscard]] constexpr bool ShouldPresentSceneFrame( const U8 stableFrames, const bool sceneDrawn ) noexcept
    {
        return stableFrames >= SPLASH_REVEAL_STABLE_FRAMES && sceneDrawn;
    }

    [[nodiscard]] constexpr bool ShouldCompleteSplashHandoff( const bool scenePresentationPending,
                                                              const bool sceneDrawSubmitted,
                                                              const bool presentSucceeded ) noexcept
    {
        return scenePresentationPending && sceneDrawSubmitted && presentSucceeded;
    }
} // namespace Startup

namespace FrameArena
{
    constexpr size_t MAIN_THREAD_INITIAL_BYTES = 4u * 1024u * 1024u;
    constexpr size_t WORKER_INITIAL_BYTES      = 256u * 1024u;
    constexpr size_t RING_SLOT_INITIAL_BYTES   = 2u * 1024u * 1024u;
    constexpr size_t SLAB_MIN_BYTES            = 64u * 1024u;
    constexpr size_t SLAB_MAX_GROWTH_BYTES     = 16u * 1024u * 1024u;
    constexpr size_t SLAB_ALIGNMENT            = 64u;
    constexpr size_t OVERSIZE_ROUNDING_BYTES   = 4u * 1024u;
    constexpr size_t MAX_SINGLE_ALLOCATION_BYTES = 1024u * 1024u * 1024u;
    constexpr U32    SHRINK_INTERVAL_RESETS    = 120u;
    constexpr U32    SHRINK_HEADROOM_PERCENT   = 125u;
    constexpr size_t FORMAT_MIN_TAIL_BYTES     = 256u;
    constexpr size_t FORMAT_TAIL_WINDOW_BYTES  = 1024u;
    constexpr U8     FORMAT_MAX_PASSES         = 3u;
    constexpr size_t SOFT_LIMIT_BYTES          = 256u * 1024u * 1024u;
    constexpr size_t LONG_LIVED_WARNING_BYTES  = 32u * 1024u * 1024u;
    constexpr U32    LONG_LIVED_WARNING_FRAMES = 300u;
    constexpr size_t MAX_TELEMETRY_SLOTS       = 256u;
    constexpr bool   DEBUG_CHECKS       = Build::IS_DEBUG_BUILD || Build::IS_PROFILE_BUILD;
    constexpr bool   CHECK_OWNER_THREAD = DEBUG_CHECKS;
    constexpr bool   FILL_ON_ALLOCATE   = Build::IS_DEBUG_BUILD;
    constexpr bool   POISON_ON_RESET    = Build::IS_DEBUG_BUILD || Build::IS_PROFILE_BUILD;
} // namespace FrameArena

namespace CommandMemory
{
    constexpr size_t MIN_COMMAND_CHUNK_BYTES = 4u * 1024u;
    constexpr size_t MAX_COMMAND_CHUNK_BYTES = 64u * 1024u;
    constexpr size_t INLINE_COMMAND_CHUNKS = 4u;
    constexpr size_t ALIGNMENT = 64u;
    constexpr U8 MIN_CLASS_SHIFT = 6u;
    constexpr U8 MAX_CLASS_SHIFT = 20u;
    constexpr size_t MAX_RETAINED_BYTES = 64u * 1024u * 1024u;
    constexpr size_t TRIM_WINDOW_FRAMES = 120u;
    constexpr size_t QUEUE_CAPACITY = 1024u;
    constexpr size_t MIN_QUEUE_PRODUCERS = 64u;
    constexpr size_t MAX_TRIM_BLOCKS_PER_CLASS = 16u;
}

constexpr float ALPHA_DISCARD_THRESHOLD = 1.f - 0.05f;

constexpr unsigned char MINIMUM_VULKAN_MINOR_VERSION = 4u;
constexpr unsigned char DESIRED_VULKAN_MINOR_VERSION = 4u;

/// Application desired framerate for physics and input simulations
constexpr U16 TARGET_FRAME_RATE = 60;

/// Maximum number of active frames until we start waiting on a fence/sync
constexpr U8 MAX_FRAMES_IN_FLIGHT = 3u;

/// The same limit for low-latency projects: the frame being built and at most one more that the GPU still has to finish
constexpr U8 LOW_LATENCY_FRAMES_IN_FLIGHT = 2u;
static_assert( LOW_LATENCY_FRAMES_IN_FLIGHT > 0u && LOW_LATENCY_FRAMES_IN_FLIGHT < MAX_FRAMES_IN_FLIGHT );

/// Application update rate divisor: state updates per second = TARGET_FRAME_RATE / TICK_DIVISOR
/// TICK_DIVISOR = 1 ticks at the target frame rate (60Hz). See Docs/Decisions/0046-fixed-tick-rate.md.
constexpr U8 TICK_DIVISOR = 1u;

/// The minimum threshold needed for a threaded loop to use sleep. Update intervals below this threshold will not use sleep!
constexpr U16 MIN_SLEEP_THRESHOLD_MS = 5u;

/// Minimum required RAM size (in bytes) for the current build. We will probably fail to initialise if this is too low.
/// Per frame memory arena and GPU object arena both depend on this value for up-front allocations
constexpr size_t REQUIRED_RAM_SIZE_IN_BYTES = 2u * (1024u * 1024 * 1024); //2Gb

/// How many tasks should we keep in a per-thread pool to avoid using new/delete (must be power of two)
constexpr U32 MAX_POOLED_TASKS = 1 << 16;

/// How many worker-assisted Parallel_For calls can have live shared state per task pool (must be power of two).
/// Extra calls run their partitions inline on the caller.
constexpr U32 MAX_PARALLEL_FOR_STATES = 128u;
constexpr size_t TASK_BODY_INLINE_BYTES = 64u;
constexpr size_t TASK_COMPLETION_INLINE_BYTES = 32u;

/// How long a task pool worker sleeps without work before it wakes to reset its frame arena and check the worker limit
constexpr U32 TASK_WORKER_IDLE_WAIT_MS = 100u;
/// How many times a worker checks for new work before it sleeps
constexpr I32 TASK_WORKER_SPIN_COUNT = 1000;

/// Smallest run a ParallelStableSort partition sorts before its merge passes. Smaller runs cost more in task overhead than they save.
constexpr U32 PARALLEL_SORT_MIN_PARTITION_SIZE = 128u;

/// How many nodes a view updates the transforms and materials of in one piece. Only the first view to reach a node in a frame updates it,
/// so most views have little to do, and handing over a smaller piece and waiting for it takes longer than doing it.
constexpr U32 NODE_DATA_PARTITION_SIZE = 256u;

/// Maximum number of bones available per node
constexpr U16 MAX_BONE_COUNT_PER_NODE = 1 << 7;

/// Poses that a compute pass turns into skin palettes (SkinPalettePass.h)
namespace SkinPalettes
{
    /// Invocations that share one pose in buildSkinPalettes.glsl
    constexpr U32 GROUP_SIZE = 64u;
    /// Skeletons with more joints are evaluated on the CPU. The shader holds a whole pose in shared memory, 48 bytes per joint,
    /// and devices have to offer only 16 KiB of it.
    constexpr U32 MAX_JOINTS = 256u;
}

/// Characters skinned in a compute pass ahead of the draws (SkinnedVertexPool.h)
namespace SkinnedVertices
{
    /// Vertices per workgroup in skinVertices.glsl
    constexpr U32 GROUP_SIZE = 64u;
}

/// Containers sized by the number of nodes in a frame start at INITIAL_NODE_CAPACITY and grow to the high-water mark of the demand
/// they have seen (see Core/Headers/HighWaterCapacity.h). None of them limits how many nodes a frame can draw.
namespace NodeCapacity
{
    /// Starting capacity of every node-count container. Scenes below it never grow anything
    constexpr U32 INITIAL_NODE_CAPACITY = 1u << 10;
    /// Extra room added when a container grows, in percent of the demand that triggered the growth
    constexpr U32 GROWTH_HEADROOM_PERCENT = 25u;
    /// Grown capacities are rounded up to a multiple of this (power of two) so that small fluctuations in demand do not regrow them
    constexpr U32 GROWTH_GRANULARITY = 256u;
}

/// Render bins with fewer items sort on the calling thread
constexpr U32 RENDER_BIN_PARALLEL_SORT_THRESHOLD = 1024u;

/// Estimated maximum number of materials used in a single frame by all passes combined
constexpr U16 MAX_CONCURRENT_MATERIALS = 1 << 14;

/// Maximum number of concurrent clipping planes active at any time (can be changed per-call)
/// High numbers for CLIP/CULL negatively impact number of threads run on the GPU. Max of 6 for each (ref: nvidia's "GPU-DRIVEN RENDERING" 2016)
constexpr U8 MAX_CLIP_DISTANCES = 3u;

/// Same as MAX_CLIP_DISTANCES, but for culling instead. This number counts towards the maximum combined clip&cull distances the GPU supports
/// Value is capped between [0, GPU_MAX_DISTANCES - MAX_CLIP_DISTANCES)
constexpr U8 MAX_CULL_DISTANCES = 1u;

/// How many reflective objects with custom draw pass are we allowed to display on screen at the same time (e.g. Water, mirrors, etc)
/// SSR and Environment mapping do not count towards this limit. Should probably be removed in the future.
constexpr U8 MAX_REFLECTIVE_PLANAR_NODES_IN_VIEW = Build::IS_DEBUG_BUILD ? 3u : 5u;
constexpr U8 MAX_REFLECTIVE_CUBE_NODES_IN_VIEW = Build::IS_DEBUG_BUILD ? 3u : 5u;

constexpr U16 PLANAR_MIRROR_BLUR_KERNEL_SIZE = 1u; ///< Texels. Softens the reflection's aliased edges

constexpr I32 PLANAR_REFLECTION_FILTER_MARGIN = 2; ///< Texels drawn around the face, so that filtering does not reach the clear colour

namespace PlanarFilter { ///< See PlanarReflectionFilter and iblComposition.cmn
    constexpr U8 LEVEL_COUNT = 6u;                 ///< Blurred levels after the sharp one, each half the size of the one before
    constexpr U32 SAMPLE_COUNT = 32u;              ///< Image reads per texel of each blurred level
    constexpr U32 GROUP_SIZE = 8u;                 ///< Local size on both axes
    constexpr F32 MIN_ROUGHNESS = 0.05f;           ///< Surfaces up to this roughness read the sharp level
    constexpr F32 MAX_ROUGHNESS = 0.8f;            ///< Of the last level. Rougher surfaces show the probes alone
    constexpr F32 FADE_START = 0.5f;               ///< The reflection starts to give way to the probes here
    constexpr F32 MAX_CONTACT_SHARPNESS = 10.f;    ///< Divides the roughness where an object touches the surface
    constexpr F32 SHIFT_SCALE = 0.085f;            ///< Screen fraction by which a unit of normal tilt shifts the lookup
    constexpr F32 MAX_SHIFT = SHIFT_SCALE / 8.f;   ///< Screen fraction that the shift approaches
    constexpr F32 ORTHO_TAN_HALF_FOV = 0.4f;       ///< Stands in for the missing field of view of an orthographic view
} // namespace PlanarFilter

/// Similar to MAX_REFLECTIVE_*_NODES_IN_VIEW but for custom refraction passes (e.g. Water, special glass, etc). Also a candidate for removal
constexpr U8 MAX_REFRACTIVE_PLANAR_NODES_IN_VIEW = Build::IS_DEBUG_BUILD ? 2u : 4u;
constexpr U8 MAX_REFRACTIVE_CUBE_NODES_IN_VIEW = Build::IS_DEBUG_BUILD ? 2u : 4u;

/// Maximum number of environment probes we are allowed to update per frame
constexpr U8 MAX_REFLECTIVE_PROBES_PER_PASS = 6u;

/// The last mips of a prefiltered environment probe have too few texels to hold a wide specular lobe.
/// Full roughness maps to the mip this many levels above the smallest one, and the mips below it repeat that roughness.
constexpr U8 REFLECTION_PROBE_ROUGHNESS_TAIL_MIPS = 2u;

/// Widest spacing of the bloom upsample tent taps, in texels of the mip being read.
/// Taps further apart skip texels, which turns a small bright highlight into separate copies instead of a glow.
constexpr F32 BLOOM_MAX_TAP_SPACING_TEXELS = 1.5f;

/// Specular anti-aliasing of materials that opt in. [Tokuyoshi and Kaplanyan 2019, "Improved Geometric Specular Antialiasing"]
/// Variance of the pixel filter, in pixels squared: a filter with a standard deviation of half a pixel.
constexpr F32 SPECULAR_AA_PIXEL_VARIANCE = 0.25f;
/// The most the filter adds to the squared GGX width. Without it a strongly curved surface would turn fully rough.
constexpr F32 SPECULAR_AA_MAX_KERNEL = 0.18f;

/// Maximum number of players we support locally. We store per-player data such as key-bindings, camera positions, etc.
constexpr U8 MAX_LOCAL_PLAYER_COUNT = 4u;

/// Maximum number of nested debug scopes we support in the renderer
constexpr U8 MAX_DEBUG_SCOPE_DEPTH = 32u;

/// Stencil bit ownership. See Docs/Decisions/0008-stencil-buffer.md.
namespace Stencil {
    /// Bits 0-3 belong to game projects. Engine passes never read or write them.
    constexpr U8 GAME_BITS_MASK = 0x0Fu;
    /// Bits 4-6 hold the highlight channel: 0 = none, 1-7 = channel.
    constexpr U8 HIGHLIGHT_CHANNEL_SHIFT = 4u;
    constexpr U8 HIGHLIGHT_CHANNEL_MASK = 0x70u;
    /// Bit 7 marks samples covered by the OIT pass, and outline samples once a highlight channel is set.
    constexpr U8 OIT_COVERAGE_BIT = 0x80u;

    constexpr U8 NO_HIGHLIGHT_CHANNEL = 0u;
    constexpr U8 TEAM_HIGHLIGHT_CHANNEL_COUNT = 5u; // channels 1-5, set by game projects
    constexpr U8 HOVER_HIGHLIGHT_CHANNEL = 6u;
    constexpr U8 SELECTION_HIGHLIGHT_CHANNEL = 7u;
    constexpr U8 HIGHLIGHT_CHANNEL_COUNT = SELECTION_HIGHLIGHT_CHANNEL + 1u;

    constexpr U8 HIGHLIGHT_OUTLINE_WIDTH = 2u; // pixels

    static_assert((GAME_BITS_MASK & HIGHLIGHT_CHANNEL_MASK) == 0u && (GAME_BITS_MASK & OIT_COVERAGE_BIT) == 0u && (HIGHLIGHT_CHANNEL_MASK & OIT_COVERAGE_BIT) == 0u);
    static_assert((GAME_BITS_MASK | HIGHLIGHT_CHANNEL_MASK | OIT_COVERAGE_BIT) == 0xFFu);
    static_assert((HIGHLIGHT_CHANNEL_MASK >> HIGHLIGHT_CHANNEL_SHIFT) == SELECTION_HIGHLIGHT_CHANNEL);
    static_assert(TEAM_HIGHLIGHT_CHANNEL_COUNT < HOVER_HIGHLIGHT_CHANNEL);
} // namespace Stencil

namespace Lighting {
    /// How many lights (in order as passed to the shader for the node) should cast shadows
    constexpr U8 MAX_SHADOW_CASTING_DIRECTIONAL_LIGHTS = 2u;
    constexpr U8 MAX_SHADOW_CASTING_POINT_LIGHTS = 4u;
    constexpr U8 MAX_SHADOW_CASTING_SPOT_LIGHTS = 6u;

    /// Maximum number of shadow casting lights processed per frame
    constexpr U8 MAX_SHADOW_CASTING_LIGHTS = MAX_SHADOW_CASTING_DIRECTIONAL_LIGHTS + MAX_SHADOW_CASTING_POINT_LIGHTS + MAX_SHADOW_CASTING_SPOT_LIGHTS;

    /// Used for CSM or PSSM to determine the maximum number of frustum splits
    constexpr U8 MAX_CSM_SPLITS_PER_LIGHT = 4u;

    /// Fewest directional shadow slots the cascaded shadow maps hold, as a power of two. A slot is one shadow-casting
    /// directional light seen by one local player and holds one layer per cascade (decision 0053).
    constexpr U8 MIN_CSM_SLOTS = 2u;
    /// Smallest cascade resolution that halving for extra slots reaches. A lower configured resolution is kept as is.
    constexpr U16 MIN_CSM_SLOT_RESOLUTION = 512u;
    constexpr U32 MIN_SHADOW_MAP_RESOLUTION = 16u;
    constexpr U32 MAX_SHADOW_MAP_RESOLUTION = 4096u;

    /// Maximum excess radius retained to avoid resampling fine shadows during a zoom.
    constexpr F32 CSM_RADIUS_SLACK = 1.f / 16.f;

    /// Shortest distance, in metres, that every cascade reaches from its centre towards the light. Tall casters that stand
    /// outside a small near cascade (roofs, walls, canopies) otherwise fall behind its near plane and leak light.
    constexpr F32 CSM_MIN_LIGHT_REACH_M = 50.f;

    /// Smallest caster, by its largest bounding-box side in metres, drawn into a cascade that starts at or beyond a distance
    /// from the camera. Bands are sorted by distance; the farthest one reached applies.
    struct CSMCasterSizeBand
    {
        F32 _fromDistance{ 0.f };
        F32 _minExtent{ 0.f };
        bool _drawsMarkedCasters{ false }; ///< Casters flagged SHADOW_AT_ANY_SIZE are drawn even if they are smaller
    };
    inline constexpr CSMCasterSizeBand CSM_CASTER_SIZE_BANDS[] = {
        { ._fromDistance = 0.f,  ._minExtent = 0.025f, ._drawsMarkedCasters = true },
        { ._fromDistance = 15.f, ._minExtent = 1.75f,  ._drawsMarkedCasters = true },
        { ._fromDistance = 90.f, ._minExtent = 75.f,   ._drawsMarkedCasters = false },
    };

    /// Farthest occluder distance, in metres, that directional soft shadows (VSSM) search for when sizing a penumbra. Higher occluders soften no further
    constexpr F32 SOFT_SHADOW_SEARCH_DISTANCE_M = 8.f;
    /// Widest soft-shadow filter, in texels of a light's coarsest active cascade. Applied in metres so every cascade clamps to the same world size
    constexpr F32 SOFT_SHADOW_MAX_FILTER_TEXELS = 64.f;
    /// Largest directional light source angle, in degrees, that the editor accepts
    constexpr F32 MAX_SHADOW_SOURCE_ANGLE_DEGREES = 10.f;
    /// A screen-space shadow ray starts in front of its surface if the cosine between the ray and the surface's normal is above
    /// this. The same limit decides whether a surface is turned towards the sun. More than zero, so that the error in a normal
    /// rebuilt from depth does not shade grazing surfaces
    constexpr F32 SCREEN_SPACE_SHADOW_MIN_FACING_COSINE = 0.05f;

    /// World AO keeps one top-down depth map per level, each centred on the camera. Finer levels come first
    constexpr U8 WORLD_AO_LEVEL_COUNT = 2u;
    /// Distance, in whole metres, from the centre of each world AO level to its edges
    constexpr U16 WORLD_AO_LEVEL_EXTENTS[WORLD_AO_LEVEL_COUNT] = { 75u, 500u };
    /// Texels along each side of every world AO level
    constexpr U16 WORLD_AO_RESOLUTION = 2048u;
    /// Bits per world AO depth texel: 16 (unsigned normalised) or 32 (float). 16 bits resolve about 1/65535 of the scene's
    /// static height range plus margins, so a world several kilometres tall needs 32
    constexpr U8 WORLD_AO_DEPTH_BITS = 16u;
    constexpr F32 WORLD_AO_MIN_CASTER_EXTENT = 1.75f; ///< Metres. Casters smaller than this along every axis stay out of world AO

    /// Maximum number of lights we process per frame. We need this upper bound for pre-allocating arrays and setting up shaders. Increasing it shouldn't hurt performance in a linear fashion
    constexpr U16 MAX_ACTIVE_LIGHTS_PER_FRAME = 1 << 12;

    /// Light lists shorter than this sort on the calling thread
    constexpr U32 PARALLEL_SORT_THRESHOLD = 512u;
    /// Scenes with fewer lights update their bounding volumes on the calling thread
    constexpr U32 PARALLEL_BOUNDS_UPDATE_THRESHOLD = 512u;
    /// Lights per Parallel_For partition when updating bounding volumes
    constexpr U32 BOUNDS_UPDATE_PARTITION_SIZE = 256u;
    /// Inline capacity for shadow casters whose transform changed on the latest simulation tick; larger lists grow on the heap and keep that capacity
    constexpr U16 INTERPOLATING_SHADOW_CASTERS_INLINE = 512u;

    /// These settings control the clustered renderer and how we batch lights per tile & cluster
    namespace ClusteredForward {
        /// Upper limit of lights used in a cluster. The lower, the better performance at the cost of pop-in/glitches. At ~100, any temporal issues should remain fairly hidden
        constexpr U16 MAX_LIGHTS_PER_CLUSTER = 100u;

        /// Controls compute shader dispatch. e.g. Dispatch Z count = CLUSTERS_Z / CLUSTERS_Z_THREADS
        constexpr U8 CLUSTERS_X = 16u;
        constexpr U8 CLUSTERS_Y = 8u;
        constexpr U8 CLUSTERS_Z = 24u; 
        constexpr U8 CLUSTERS_X_THREADS = CLUSTERS_X;
        constexpr U8 CLUSTERS_Y_THREADS = CLUSTERS_Y;
        constexpr U8 CLUSTERS_Z_THREADS = CLUSTERS_Z / 6u;
        constexpr U16 MAX_COMPUTE_THREADS = 1024u; //Value from some random, old D3D spec, I think ...

        // This may not be a hard requirement but for now it works fine
        static_assert(CLUSTERS_X_THREADS * CLUSTERS_Y_THREADS * CLUSTERS_Z_THREADS <= MAX_COMPUTE_THREADS);
    } // namespace ClusteredForward
} // namespace Lighting

namespace Networking {
    /// How often should the client send messages to the server
    constexpr U16 NETWORK_SEND_FREQUENCY_HZ = 20;

    /// How many times should we try to send an update to the server before giving up?
    constexpr U16 NETWORK_SEND_RETRY_COUNT = 3;

    /// File types that clients and servers exchange. Data only: never add programs, libraries or scripts, Luau included.
    inline constexpr std::string_view FILE_EXTENSIONS[] = { "csv", "dds", "hdr", "jpeg", "jpg", "json", "ogg", "png", "raw", "tga", "txt", "wav", "xml" };
    /// Where a client keeps received files, inside the scene folder and apart from the project's own files
    inline constexpr std::string_view RECEIVED_FOLDER_NAME = "Received";
    /// Folders of a scene that a server never sends from, in any letter case: node saves and files it received itself
    inline constexpr std::string_view PRIVATE_FOLDERS[] = { "nodes", RECEIVED_FOLDER_NAME };
    constexpr size_t MAX_FILE_NAME_LENGTH = 128u;
    /// Folder and file name together, relative to the scene folder
    constexpr size_t MAX_FILE_PATH_LENGTH = 200u;
    constexpr size_t MAX_FILE_BYTES = 16u * 1024u * 1024u;
    /// Largest packet body a peer may announce. The connection closes on a larger one, before any memory is reserved for it
    constexpr size_t MAX_PACKET_BODY_BYTES = 64u * 1024u;
    /// The same for a packet that carries a file the client asked for: room for the file, its names and the length prefixes
    constexpr size_t MAX_FILE_PACKET_BODY_BYTES = MAX_FILE_BYTES + MAX_PACKET_BODY_BYTES;
    /// Packets of one connection that may wait for the thread that handles them. The connection closes on the next one. A peer that
    /// sends 60 packets a second reaches this after a stall of 17 seconds
    constexpr U32 MAX_WAITING_PACKETS = 1024u;
    /// Opcodes below this one belong to the engine
    constexpr U16 FIRST_GAME_OPCODE = 0x1000u;
    /// How many opcodes a game may register, counted from FIRST_GAME_OPCODE
    constexpr size_t MAX_GAME_OPCODES = 256u;
    /// Total a client accepts over one connection, a scene's received files may take on its disk, and a server sends to one client
    /// network for as long as it runs. A client network is one IPv4 address or one IPv6 /64 prefix, which a single machine can own
    constexpr U64 MAX_SESSION_FILE_BYTES = 128u * 1024u * 1024u;
    /// Total a server sends to all clients for as long as it runs
    constexpr U64 MAX_SERVER_FILE_BYTES = 2048u * 1024u * 1024ull;
    /// Client networks a server sends files to for as long as it runs
    constexpr size_t MAX_FILE_CLIENT_NETWORKS = 256u;
    /// Files a client may be waiting for at once, and requests a server keeps per connection
    constexpr size_t MAX_OPEN_FILE_REQUESTS = 64u;
    /// A server refuses further connections until one closes
    constexpr size_t MAX_SERVER_CONNECTIONS = 16u;
    /// How long a peer may take to finish a graceful disconnect before its connection is closed anyway
    constexpr U32 GRACEFUL_CLOSE_TIMEOUT_MS = 10'000u;

    /// Largest datagram of a NetLink. Stays below the size at which common internet paths split or drop UDP packets
    constexpr size_t MAX_DATAGRAM_BYTES = 1200u;
    /// Machines that a UdpHost lets in at once. More than play together, so the game can tell the others why they cannot
    constexpr size_t MAX_UDP_LINKS = 8u;
    /// Ended connections a UdpHost remembers, so that a late knock does not bring one back
    constexpr size_t MAX_UDP_DEPARTURES = 64u;
    /// Asked of the operating system for each direction of a UDP socket. It may give much less. Holds what two players send in 5 seconds
    /// if every datagram is full. A side that stalls loses the rest, and channels send again what matters
    constexpr I32 UDP_BUFFER_BYTES = 1024 * 1024;
    /// Datagrams a UDP socket reads per tick. Limits what a flood costs
    constexpr U32 MAX_UDP_READS_PER_TICK = 512u;
    /// Datagrams that wait in one direction of a link before it drops more. Holds one per tick at the longest simulated delay.
    constexpr size_t MAX_QUEUED_DATAGRAMS = 128u;
    /// Packed size of a message that a channel keeps until the peer confirms it
    constexpr size_t MAX_RELIABLE_MESSAGE_BYTES = 256u;
    /// Reliable messages a channel keeps in each direction. A power of two
    constexpr size_t MAX_RELIABLE_MESSAGES = 128u;
} // namespace Networking

namespace Scripting {
    /// Distinct error messages one script logs before it stops logging new ones until its body runs again
    constexpr size_t MAX_LOGGED_ERRORS = 32u;
    constexpr size_t MAX_FAILED_SOUNDS = 32u; ///< Names one scene remembers after they failed to load. Later ones fail without a log message
    /// Upper bound for a Luau VM with the standard libraries after a trivial body ran (measured about 330 KB)
    constexpr size_t EMPTY_VM_MEMORY_BUDGET_BYTES = 384u * 1024u;
    /// How often hot reload checks again for a script directory that does not exist yet
    constexpr U32 WATCH_RETRY_INTERVAL_MS = 1000u;
} // namespace Scripting

namespace Audio {
    /// Fewest channels the SDL mixer mixes in. SDL_mixer's stereo panning writes two channels even on mono output
    constexpr I32 MIN_MIX_CHANNELS = 2;
    /// Highest rate the SDL mixer mixes at. FluidSynth renders MIDI at 96 kHz at most
    constexpr I32 MAX_MIX_FREQUENCY_HZ = 48000;
    /// Positional sounds play at full volume up to this distance from the listener, in metres, and fade with 1/distance beyond it
    constexpr F32 REFERENCE_DISTANCE_M = 4.f;
} // namespace Audio

namespace Sky {
    /// The procedural clouds' noise and weather textures both repeat over this distance (sky.glsl samples them at
    /// 0.00008 and 0.00006 repeats per metre), so the wind and shape offsets wrap here without a seam.
    constexpr F32 CLOUD_PATTERN_PERIOD_METRES = 50'000.f;
    /// Cloud speed, in metres per second, for each unit of scene wind speed
    constexpr F32 DEFAULT_CLOUD_WIND_SPEED = 30.f;
    /// Metres per second the cloud noise rises through the clouds, which changes their shape
    constexpr F32 DEFAULT_CLOUD_SHAPE_SPEED = 15.f;
    /// Share of the sun's light thick clouds take from the ground below them
    constexpr F32 DEFAULT_CLOUD_SHADOW_STRENGTH = 0.85f;
    /// Height of a direction (y of its unit vector) below which the sky fades its clouds out towards the horizon
    constexpr F32 CLOUD_HORIZON_FADE_HEIGHT = 0.4f;
    /// Metres above the underside of the clouds over which their shadows fade out: a peak that rises through them stands in the sun
    constexpr F32 CLOUD_SHADOW_FADE_METRES = 1000.f;
    /// Metres above the underside of the clouds at which the map's texels lie, roughly the middle of the clouds' mass in a layer
    /// 2500 m thick. A light that turns between two redraws then shifts the upper and the lower parts of a shadow in opposite ways,
    /// not the whole shadow.
    constexpr F32 CLOUD_SHADOW_REFERENCE_METRES = 750.f;
    /// The cloud shadow map covers one repeat of the cloud pattern: 2048 texels of about 24 m, one byte each
    constexpr U32 CLOUD_SHADOW_RESOLUTION = 2048u;
    /// Rows redrawn per frame while the clouds or the sun change, so a full redraw takes 64 frames
    constexpr U32 CLOUD_SHADOW_ROWS_PER_FRAME = 32u;
    /// Most rows redrawn per frame, unless the light races across the sky: a full redraw in 8 frames
    constexpr U32 CLOUD_SHADOW_MAX_ROWS_PER_FRAME = 256u;
    /// Metres the shadows in a row may shift after it was drawn before more rows are redrawn per frame
    constexpr F32 CLOUD_SHADOW_MAX_SHIFT = 100.f;
    /// The same while the light races, when any number of rows may be redrawn: rows that lag behind in turns look like steps
    /// that run across the landscape
    constexpr F32 CLOUD_SHADOW_RACE_MAX_SHIFT = 10.f;
    /// A light races if it turns faster than this: a day that lasts less than 8 minutes. The sun of a day of 20 minutes turns 0.3 degrees per second.
    constexpr F32 CLOUD_SHADOW_RACE_DEGREES_PER_SECOND = 0.75f;
    /// Seconds without a move after which a light no longer races. A sun may move in steps of half a minute, but one fast enough to
    /// race takes less time than this between two of them. So a jump after a rest is no race, however far it goes.
    constexpr F32 CLOUD_SHADOW_RACE_PAUSE_SECONDS = 0.25f;
    /// Samples along each ray through the cloud layer
    constexpr U32 CLOUD_SHADOW_STEPS = 32u;
    /// Workgroup width and height of cloudShadow.glsl
    constexpr U32 CLOUD_SHADOW_GROUP_SIZE = 8u;
} // namespace Sky

namespace DayNight {
    constexpr F32 AMBIENT_FADE_START_DEGREES = 10.f; ///< Below this altitude of the sun the flat ambient light fades

    /// Spread the horizon fade over several updates of the scene clock, even at the equator.
    constexpr F32 SUN_FADE_END_DEGREES = 2.f;

    /// The day/night cycle moves the sun in steps of this size, about a 25th of the sun's disc: too small to see, but large enough
    /// that a scene at real-time speed redraws its cached shadows only every 5 seconds
    constexpr F32 SUN_STEP_DEGREES = 0.02f;
    constexpr D64 SECONDS_PER_DAY = 86400.0;
    constexpr F32 CLOCK_JUMP_SECONDS = 60.f; ///< A clock set from outside that moves further than this in one update has jumped

    constexpr F32 SKY_LIGHT_SUN_STEP_DEGREES = 3.f;       ///< Sun movement between two sky light captures
    constexpr F32 SKY_LIGHT_LOW_SUN_STEP_DEGREES = 0.5f;  ///< The same, between the two altitudes below
    constexpr F32 SKY_LIGHT_LOW_SUN_MIN_DEGREES = -12.f;
    constexpr F32 SKY_LIGHT_LOW_SUN_MAX_DEGREES = 10.f;

    /// Sun calendar date used when a scene's `<dayNight><timeOfDay>` omits day or month: 21 June, the northern summer solstice
    constexpr U8 DEFAULT_SUN_DAY = 21u;
    constexpr U8 DEFAULT_SUN_MONTH = 6u;
    /// Year for every scene sun date. It is not authored; a non-leap year keeps 29 February out of scene data
    constexpr I32 SUN_YEAR = 2025;

    /// Default scene weather: cloud coverage drifts between these bounds, one way in about a minute. They sit around the default
    /// sky's coverage. A scene with a cloudier or clearer sky has to set its own in `<dayNight><clouds>`
    constexpr F32 CLOUD_DRIFT_COVERAGE_PER_SECOND = 0.0015f;
    constexpr F32 CLOUD_DRIFT_MIN_COVERAGE = 0.1f;
    constexpr F32 CLOUD_DRIFT_MAX_COVERAGE = 0.2f;
} // namespace DayNight

/// Error callbacks, validations, buffer checks, etc. are controlled by this flag. Heavy performance impact!
constexpr bool ENABLE_GPU_VALIDATION = !Build::IS_SHIPPING_BUILD;

/// Scan changes to shader source files, script files, etc to hot-reload assets. Isn't needed in shipping builds or without the editor enabled
constexpr bool ENABLE_LOCALE_FILE_WATCHER = !Build::IS_SHIPPING_BUILD && Build::ENABLE_EDITOR;

constexpr char DEFAULT_PROJECT_NAME[] = "Default";
constexpr char DEFAULT_SCENE_NAME[] = "Default";
constexpr char DELETED_FOLDER_NAME[] = "Deleted";
constexpr char PROJECT_CONFIG_FILE_NAME[] = "config.xml";

}  // namespace Config
}  // namespace Divide

constexpr char OUTPUT_LOG_FILE[] = "console.log";
constexpr char ERROR_LOG_FILE[] = "errors.log";

#endif  //DVD_CONFIG_H_
