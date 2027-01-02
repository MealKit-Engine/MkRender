#pragma once

#include "mkrender/Culling.h"
#include "mkrender/Image.h"
#include "mkrender/Math.h"
#include "mkrender/Mesh.h"
#include "mkrhi/Rhi.h"

#include <cmath>
#include <functional>
#include <string>

// mkrender: MealKit's forward renderer on mkrhi, with plain inputs (meshes, materials, instances, lights, camera, sprites, particles, UI quads).
// No engine headers: the host gives the window, a log callback (mkrhi::setLog), optionally a parallel-for for culling and a shader reload hook.
namespace mkrender {

class DrawList;

// Lighting model (style preset, docs/CODING_MODEL.md "Shader code"): the single project setting lightingModel decides it for the whole game.
// One shader per model is compiled at build time, and the renderer builds all pipelines in init (switching doesn't hitch)
enum class LightingModel : u8 { Pbr, Toon, Unlit };
inline constexpr u32 kLightingModelCount = 3;
inline constexpr u32 kSurfaceParamFloats = 16; // Renderer::setMaterialSurfaceParams
// The vertex variants of a surface shader with surfOffset (Forward.hlsl compiled with MK_SURFACE_VERTEX=<max meters>):
// [0] static meshes, [1] skinned (SKINNED=1). main = VSMain (also shadows), outline = VSOutline, velocity = VSVelocity
struct SurfaceVertexCode {
    mkrhi::ShaderCode main[2], outline[2], velocity[2];
    f32 maxOffset = 0.0f; // the file's //@vertex value: culling spheres grow by it
};

// For MaterialData::features, with kMaterialBlend: lit although it has an emissive color, not the magic look (a shop window with a neon sign).
// Here and not in Mesh.h: a host with mesh types of its own needs nothing for it
inline constexpr u32 kMaterialLitBlend = 16384u;

// What of a mesh to draw: see-through materials (kMaterialBlend) go over everything solid, so DrawList::submit draws the two parts at different times
enum class MeshPart : u8 { All, Solid, SeeThrough };

// Instance data copied to the GPU as is (64 bytes, identical to the HLSL Instance struct).
// The last 16 bytes are the transform of the previous frame, for the velocity of things that move on their own (TAA, motion blur): leave them out and the
// instance is taken as standing still (only the camera moves it). setPreviousTransform fills them and sets kInstancePrev.
struct InstanceData {
    Vec3 position;
    u32 color = 0xFFFFFFFF; // sRGB color made with rgba()
    Quat rotation;
    Vec3 scale{1, 1, 1};
    u32 flags = 0;
    Vec3 prevPosition{};
    u32 prevRotation = 0; // 10:10:10 snorm x y z of the unit quaternion (w >= 0 is rebuilt), see packRotation
};
static_assert(sizeof(InstanceData) == 64, "InstanceData must match the HLSL layout");

inline constexpr u32 kInstanceChecker = 1u;   // checker pattern for floors
inline constexpr u32 kInstanceHighlight = 2u; // editor selection highlight
inline constexpr u32 kInstancePrev = 4u;        // prevPosition / prevRotation hold last frame's transform (setPreviousTransform)
inline constexpr u32 kInstanceEmissiveShift = 3; // bits 3~7: own light 0..7.75 in steps of 0.25 (instanceEmissive, all opaque materials)
inline constexpr u32 kInstanceLodShift = 8;    // editor view mode Lod: bits 8~9 = drawn LOD level
// Per-instance style values (upper 22 bits of flags): changed by view/ from tick events
inline constexpr u32 kInstanceGlowShift = 10;     // bits 10~15: glow 0..1 in 64 steps (instanceGlow, all opaque materials)
inline constexpr u32 kInstanceFlashShift = 16;    // bits 16~23: flash 0..1 (blended toward white, all materials)
inline constexpr u32 kInstanceDissolveShift = 24; // bits 24~31: dissolve progress 0..1 (kMaterialDissolve materials only)
inline constexpr u32 kNoHighlight = 0xFFFFFFFFu;   // FrameParams::highlightMaterial: no material tinted
// A unit quaternion in 32 bits: x y z as 10 bit snorm (about 0.1 degrees), w is rebuilt non-negative (q and -q are the same rotation)
inline u32 packRotation(Quat q) {
    const f32 length = std::sqrt(q.x * q.x + q.y * q.y + q.z * q.z + q.w * q.w);
    const f32 s = (q.w < 0.0f ? -1.0f : 1.0f) / (length > 1e-6f ? length : 1.0f);
    const auto snorm = [](f32 v) { return static_cast<u32>(static_cast<i32>(std::lround((v < -1.0f ? -1.0f : v > 1.0f ? 1.0f : v) * 511.0f))) & 0x3FFu; };
    return snorm(q.x * s) | (snorm(q.y * s) << 10) | (snorm(q.z * s) << 20);
}
// Where the instance was last frame: what the velocity pass of TAA and motion blur moves it from. Set it only on instances that moved (a still one
// costs nothing without it, and the 10 bit rotation isn't exact enough to make a standing instance look still)
inline void setPreviousTransform(InstanceData& instance, Vec3 position, Quat rotation) {
    instance.prevPosition = position;
    instance.prevRotation = packRotation(rotation);
    instance.flags |= kInstancePrev;
}
inline u32 instanceUnit8(f32 amount) { return static_cast<u32>((amount < 0.0f ? 0.0f : amount > 1.0f ? 1.0f : amount) * 255.0f + 0.5f); }
// Puts a flash into flags: out.add(mesh, {..., instanceFlash(flags, 0.8f)})
inline u32 instanceFlash(u32 flags, f32 amount) { return (flags & ~(0xFFu << kInstanceFlashShift)) | (instanceUnit8(amount) << kInstanceFlashShift); }
inline u32 instanceDissolve(u32 flags, f32 progress) {
    return (flags & ~(0xFFu << kInstanceDissolveShift)) | (instanceUnit8(progress) << kInstanceDissolveShift);
}

// Lights the object up in its own colors: its emissive gets up to four times as bright, and its edges and surface glow (in the rim color of a rim
// material, else its base color toward white). Bloom spreads it. Not in water and translucent magic
inline u32 instanceGlow(u32 flags, f32 amount) {
    return (flags & ~(0x3Fu << kInstanceGlowShift)) | ((instanceUnit8(amount) >> 2) << kInstanceGlowShift);
}

// Makes one object shine in its own color, however dark its surroundings are: a lit lantern, a window at night, a button that is on. strength = times
// its base color (1 = as bright as the color itself, above about 1.5 bloom spreads it, at most 7.75). It lights nothing around it: add a point light
// for that. Not in water and translucent magic. out.add(mesh, {position, color, rotation, scale, instanceEmissive(flags, 2.0f)})
inline u32 instanceEmissive(u32 flags, f32 strength) {
    const f32 steps = (strength < 0.0f ? 0.0f : strength > 7.75f ? 7.75f : strength) * 4.0f + 0.5f;
    return (flags & ~(31u << kInstanceEmissiveShift)) | (static_cast<u32>(steps) << kInstanceEmissiveShift);
}

// Editor view modes (what's expensive in the scene view, by color). Pipelines exist only in builds with debug UI; shipping builds have only None
enum class DebugView : u8 {
    None,
    Wireframe, // triangle lines
    Normals,   // normal direction = color
    Lod,       // LOD 0 green, 1 yellow, 2 red
    Overdraw,  // number of times the same pixel was drawn = brightness (additive without depth test)
    Features,  // material features: outline red, wind green, rim blue, dissolve yellow (summed when combined), none gray
    // The modes below are built only with MKRENDER_DEBUG_VIEWS (their shader code is not in shipping builds) and use the PBR shader
    BaseColor,       // base color after texture and factor, before lighting
    Roughness,       // roughness as gray
    Metallic,        // metallic as gray
    Emissive,        // emissive color only
    SunOnly,         // sun diffuse + specular with its shadow, no ambient or reflections
    AmbientOnly,     // ambient diffuse (sky/HDRI light on the surface)
    ReflectionsOnly, // environment reflection (probe/HDRI specular)
    ShadowCascades,  // sun shadow cascade: 0 green, 1 yellow, 2 orange, 3 blue, beyond the shadow distance gray
    MipLevel,        // mip level the base color is sampled from: blue (0) to red (5 or more)
    TexelDensity,    // base color texels per meter: blue 16 or fewer, green 256, red 4096 or more
    LightClusters,   // Forward+: point lights in the pixel's cluster, blue (1) to red (most kept), magenta where a cluster lost lights; gray without Forward+
    Count
};

constexpr u32 rgba(u8 r, u8 g, u8 b, u8 a = 255) {
    return static_cast<u32>(r) | (static_cast<u32>(g) << 8) | (static_cast<u32>(b) << 16) | (static_cast<u32>(a) << 24);
}

// One particle (32 bytes like HLSL Particle, shaders/Particle.hlsl). A round quad facing the camera, after opaque 3D,
// depth tested only (no writes) and blended with premultiplied alpha. Additive particles output alpha 0 (one pipeline)
struct Particle {
    Vec3 position;
    f32 size = 0.1f;   // diameter (meters)
    u32 color = 0xFFFFFFFF; // sRGB RGBA8 (rgba()), straight alpha
    f32 rotation = 0.0f; // radians (in screen space)
    u32 flags = 0;       // kParticleAdditive; bits 16..31 = soft fade distance in millimeters (kParticleSoftShift, 0 = hard edge)
    f32 softness = 0.5f; // edge blur 0 (hard circle) .. 1 (blurs from the center)
};
static_assert(sizeof(Particle) == 32, "Particle must match the HLSL layout");
inline constexpr u32 kParticleAdditive = 1u;
inline constexpr u32 kParticleSoftShift = 16u; // flags >> 16: distance (mm, up to 65.5 m) over which the particle fades in front of a surface
inline constexpr u32 particleSoftFlags(f32 meters) { return meters <= 0.0f ? 0u : (meters >= 65.5f ? 65500u : static_cast<u32>(meters * 1000.0f + 0.5f)) << kParticleSoftShift; }
inline constexpr u32 kMaxParticlesPerFrame = 16384; // beyond this, from the front (upload ring 512 KB)

// A particle that needs more than a round quad (96 bytes like HLSL Look, shaders/ParticleLook.hlsl): a picture or two cells of a flipbook, a stretched
// one, a piece of a ribbon or beam, light from the scene, multiply blending, or a shader of the project's. Costs more than Particle, so plain ones stay that
struct ParticleLook {
    Vec3 position;       // center
    f32 size = 0.1f;     // across; along an axis: at its start
    Vec3 axis;           // half of the way from its start to its end; 0: a square that faces the camera. kLookFlat: the normal it lies across
    f32 sizeEnd = 0.1f;  // across, at its end. kLookTall: the height of a square
    u32 color = 0xFFFFFFFFu;    // RGBA8 (sRGB), straight alpha, at its start (the bottom of a square)
    u32 colorEnd = 0xFFFFFFFFu; // at its end
    u32 rotation = 0;    // particleBits(radians); kLookSegment: packDirection of the path at its start
    f32 softness = 0.5f; // edge blur, 0..1 (without a picture)
    u32 flags = 0;       // kLook*; bits 16..31 = soft fade distance (particleSoftFlags)
    u32 texture = ~0u;   // textureIndex of a picture with premultiplied alpha, ~0 = none
    u32 frameMix = 0;    // particleBits(0..1) of the second cell; kLookSegment: packDirection of the path at its end
    u32 life = 0;        // particleLife
    f32 uv0[4] = {0, 0, 1, 1}, uv1[4] = {0, 0, 1, 1}; // left, top, right, bottom of the cells
};
static_assert(sizeof(ParticleLook) == 96, "ParticleLook must match the HLSL layout");
inline constexpr u32 kLookAdditive = 1u;
inline constexpr u32 kLookMultiply = 2u; // darkens what is behind by its color (white changes nothing)
inline constexpr u32 kLookLit = 4u;      // lit by the sun (with its shadow), the sky and the point lights
inline constexpr u32 kLookSegment = 8u;  // a piece of a ribbon: soft across only, and its ends turn with the path so that pieces meet
inline constexpr u32 kLookFlat = 16u;    // a square lying across `axis` (0: up, flat on the ground), turned by `rotation` in that plane
inline constexpr u32 kLookSheet = 32u;   // with kLookSegment: a piece of a sheet that lies in the world (a weapon trail, Trail.h): rotation and frameMix are packDirection of its edges
inline constexpr u32 kLookTall = 64u;   // a square (axis 0, or kLookFlat) that is a rectangle: size across, sizeEnd high, before it is turned
inline constexpr u32 kMaxParticleLooksPerFrame = 32768; // beyond this, from the front (upload ring 3 MB)

// GPU particles: one emitter whose particles live in a buffer of the graphics card and are moved there (shaders/GpuParticles.hlsl), for counts the CPU
// can't move (kMaxGpuParticles). 896 bytes like the shader reads them. Give it every frame while its particles live; it steps once per frame, whatever
// the number of views. Particles hit the depth buffer, so only what the camera sees
struct GpuParticles {
    Vec3 position;                 // of the effect, now
    f32 dt = 0.0f;                 // seconds to step (0: paused)
    f32 rotation[4] = {0, 0, 0, 1};
    Vec3 inheritedVelocity;        // added to a new particle's
    f32 spare0 = 0.0f;
    f32 shape = 0.0f;              // 0 sphere, 1 cone, 2 box, 3 ring, 4 edge
    f32 radius = 0.1f, spread = 0.6f, speed = 4.0f;
    Vec3 shapeSize{1.0f, 1.0f, 1.0f};
    f32 speedRandom = 0.0f;
    Vec3 direction{0.0f, 1.0f, 0.0f}; // length 1; u and v lie across it
    f32 lifetime = 1.0f;
    Vec3 u{1.0f, 0.0f, 0.0f};
    f32 lifetimeRandom = 0.0f;
    Vec3 v{0.0f, 0.0f, 1.0f};
    f32 spare1 = 0.0f;
    Vec3 wind;
    f32 time = 0.0f;               // of the turbulence, seconds
    Vec3 attractTo;                // in the particles' space
    f32 attract = 0.0f;
    f32 vortex = 0.0f, noise = 0.0f, noiseSize = 1.0f, noiseSpeed = 0.5f;
    f32 bounce = 0.4f, friction = 0.2f, hitLoss = 0.0f, floorHeight = 0.0f; // floorHeight: world y
    f32 stretch = 0.0f;            // seconds of its way a particle is drawn along (0: a square that faces the camera)
    f32 softness = 0.5f;
    f32 cells = 1.0f, cellRate = 0.0f; // of the flipbook; cells per second, 0 = once over a particle's life
    u32 look = 0;                  // kLook* and particleSoftFlags
    u32 texture = ~0u;
    u32 state = 0;                 // kGpuParticles*
    u32 grid = 1u | 1u << 16;      // columns | rows << 16
    u32 capacity = 0;              // set by drawGpuParticles
    u32 firstBirth = 0;            // born before this step
    u32 births = 0;                // in this step
    u32 seed = 0;
    Vec3 before;                   // the effect's position one step ago
    f32 spare2 = 0.0f;
    f32 sizeGravity[16][4] = {};   // over a particle's life: size and its other side, gravity and its other side (each particle takes its own mix)
    f32 dragSpin[16][4] = {};      // drag, spin (turns per second)
    u32 color[16][2] = {};         // RGBA8 (sRGB), straight alpha
};
static_assert(sizeof(GpuParticles) == 896, "GpuParticles must match GpuParticles.hlsli");
inline constexpr u32 kGpuParticlesLocal = 1u;      // they move and turn with the effect
inline constexpr u32 kGpuParticlesReset = 2u;      // the buffer had another emitter: forget what is in it
inline constexpr u32 kGpuParticlesFloor = 4u;      // bounce off floorHeight
inline constexpr u32 kGpuParticlesDepth = 8u;      // bounce off the scene the camera sees
inline constexpr u32 kGpuParticlesCellBlend = 64u; // cells fade into each other
inline constexpr u32 kGpuParticlesCellRandom = 128u; // each starts at a cell of its own
inline constexpr u32 kGpuParticlesUpright = 256u;    // they start as the picture is drawn, not turned by chance
inline constexpr u32 kGpuParticlesGraphLook = 512u;  // size, color and rotation are what the graph's look gives
inline constexpr u32 kMaxGpuParticles = 262144;    // of one emitter (12 MB, with a graph 20 MB)
struct GpuParticlesDraw {
    u32 buffer = 0; // Renderer::createGpuParticles
    u32 shader = 0; // Renderer::createParticleShader
    GpuParticles emitter;
    std::vector<u32> graph; // a node graph of MkFx as its library packs it (shaders/GpuGraph.hlsli), for a buffer that was made for one. Empty: none
};

u32 particleBits(f32 value); // a number in ParticleLook::rotation and frameMix
u32 packDirection(Vec3 direction);
u32 particleLife(f32 life, f32 random); // both 0..1: what a project's particle shader reads
ParticleLook particleLook(const Particle& particle); // the same picture as the plain particle, for drawing both kinds in one order

// One sprite (96 bytes like HLSL Sprite, shaders/Sprite.hlsl): a textured quad in the world on the plane of its rotation
// (identity = facing -z, the 2D camera's view). Drawn after opaque 3D and before particles, depth tested without writes,
// back to front (DrawList::submit sorts by layer, then distance). The texture holds premultiplied alpha (render/Sprites.h).
// The effects at the end are all off at 0 and follow Scratch's graphic effects. They work on the sprite's own 0..1 square
// (the whole uv rect, as the image shows after flips): mosaic first, then whirl, then fisheye; the colour effects change
// the texel's straight (not premultiplied) sRGB colour before the tint. A sprite with glow or motion blur reads its texture 15 to 35 times a
// pixel: for a few characters and trails, not for a whole field of small sprites.
struct Sprite {
    Vec3 position;           // where the pivot lands
    u32 texture = 0;         // bindless index from SpriteTextures (render/Sprites.h)
    Quat rotation;           // the quad's x/y plane
    f32 width = 1.0f, height = 1.0f; // meters
    f32 pivotX = 0.5f, pivotY = 0.5f; // 0..1 from the image's left/bottom
    f32 u0 = 0.0f, v0 = 0.0f, u1 = 1.0f, v1 = 1.0f; // image rect (v down from the top), for sheet cells
    u32 color = 0xFFFFFFFF;  // tint, sRGB RGBA8 (rgba()), straight alpha
    u32 flags = 0;           // kSprite*
    i32 layer = 0;           // draw order before distance: higher layers draw over lower ones
    f32 brightness = 0.0f;   // added to the colour, -1 (black) .. 1 (white)
    f32 hueShift = 0.0f;     // hue turned by this many turns; when not 0, near-black and grey get a little colour so it shows
    f32 fisheye = 0.0f;      // lens: inside the inscribed circle, radius r shows the image at r^(1 + fisheye) (> 0 bulges; -1: its rim)
    f32 whirl = 0.0f;        // radians the centre is twisted, fading to none at the inscribed circle
    f32 mosaic = 0.0f;       // the image repeated this many times across and down (1 or less: once)
    // Light and speed around the picture. Both are drawn outside the image's edge too (the quad grows by itself); the tint's alpha fades them
    u32 glow = 0;            // light around the picture's shape: sRGB colour, alpha = strength (0 = off). Not tinted and not lit
    f32 glowSize = 0.0f;     // meters it reaches
    f32 blurX = 0.0f, blurY = 0.0f; // motion blur: the picture smeared by this much along the quad's x and y, half to each side (meters)
};
static_assert(sizeof(Sprite) == 112, "Sprite must match the HLSL layout");
inline constexpr u32 kSpriteFlipX = 1u;
inline constexpr u32 kSpriteFlipY = 2u;
inline constexpr u32 kSpritePoint = 4u; // nearest texel (pixel art) instead of linear filtering
inline constexpr u32 kSpriteLit = 8u;   // multiplied by ambient plus the frame's point lights (FrameParams::lights, no shadows); unlit sprites never read them
inline constexpr u32 kMaxSpritesPerFrame = 8192; // beyond this, the last in draw order are dropped (900 KB of the upload ring)

// One decal (64 bytes like HLSL Decal, shaders/Decal.hlsl): a picture projected onto the opaque 3D inside an oriented box, along the box's y axis
// (the picture lies on its x/z plane, u along x, v along z). Opt-in (Renderer::setDecals; the scene pass then keeps its depth). Drawn after opaque 3D, before
// sprites and particles, in the order given (later over earlier), premultiplied alpha, unlit. A surface that faces away from the box's y axis fades out
// (so a floor decal doesn't smear up a wall) and so do the box's two y ends. The texture holds premultiplied alpha (render/Sprites.h)
struct Decal {
    Vec3 position;            // box center
    u32 texture = 0;          // bindless index from SpriteTextures (render/Sprites.h)
    Quat rotation;            // box orientation
    Vec3 halfExtents{0.5f, 0.5f, 0.5f}; // meters: x, z = picture size / 2, y = how far through surfaces it reaches / 2
    u32 color = 0xFFFFFFFF;   // tint, sRGB RGBA8 (rgba()), straight alpha (alpha = opacity)
    f32 u0 = 0.0f, v0 = 0.0f, u1 = 1.0f, v1 = 1.0f; // image rect
};
static_assert(sizeof(Decal) == 64, "Decal must match the HLSL layout");
inline constexpr u32 kMaxDecalsPerFrame = 2048; // beyond this, the last in draw order are dropped (128 KB of the upload ring)

// One screen distortion (a world position bends the picture around it, the uber pass of post). No pass or target: the post shader loops over the (at most
// kMaxDistortionsPerFrame) distortions of the frame, so a frame without any pays nothing. thickness 0 = a soft disc (heat haze), above 0 = a ring whose band is that
// fraction of the radius wide at the outer edge (a shockwave; the caller grows radius). strength is in fractions of the screen height at the peak: positive pushes
// the picture outward from the center, negative pulls it in. wobble 0..1 turns the radial push into rippling waves (heat haze). Main view only, not hidden
// by objects in front of it, and not drawn at all when the center is behind the camera
struct Distortion {
    Vec3 position;
    f32 radius = 1.0f;     // world units (outer edge)
    f32 strength = 0.03f;
    f32 thickness = 0.0f;
    f32 wobble = 0.0f;
};
inline constexpr u32 kMaxDistortionsPerFrame = 16;

// A splash or wake ring on water (kMaterialWater sheets within 1 m of position.y): it grows from position and fades out in 2.2 seconds. View only,
// the waves' normal alone moves. Give them in FrameParams every frame while they live; beyond kMaxRipplesPerFrame, from the front
struct Ripple {
    Vec3 position;
    f32 age = 0.0f;      // seconds since it started
    f32 strength = 1.0f; // 1 = a clear splash, about 0.3 = a swimmer's wake
};
inline constexpr u32 kMaxRipplesPerFrame = 32;

// A body of water for the picture: a box with a flat surface at max.y (the view's copy of the game's water volumes). Surfaces inside it get what
// is set here; the water sheet itself is a kMaterialWater mesh. View only
struct WaterArea {
    Vec3 min, max;
    Vec3 flow;            // m/s: the sheet's detail waves, foam streaks and the caustics move with it
    f32 caustics = 0.0f;  // moving light pattern of the sun on surfaces under the surface (0 = off, 1 = clear)
    f32 wetBand = 0.0f;   // surfaces under the surface and up to this many meters above it look wet: darker, and glossy above (0 = off)
};
inline constexpr u32 kMaxWaterAreas = 8; // further ones are ignored

// Screen area (pixels) to draw 3D in. Whole window if width is 0.
struct Viewport {
    f32 x = 0.0f, y = 0.0f, width = 0.0f, height = 0.0f;
};

// One reflection probe (a scene reflection_probe object, filled by render::probes (render/ModelDraw.h)). An object uses the reflection cube of the one probe
// whose influence box contains its position with the closest center (no blending). If in no box, the sky HDRI reflection
struct ReflectionProbe {
    Vec3 position;     // baked position = influence box center
    Vec3 halfExtents;  // influence box (axis-aligned, world)
    u32 id = 0; // Renderer::createProbe index (0 = none, skipped)
};
inline constexpr u32 kMaxReflectionProbes = 64; // the CPU scans them all per object (per-scene limit is the project setting probeMaxCount)

// One point light (a scene point_light object = render::addSceneLights; brief lights from view-side effects are added by view/). Shadows only with castShadow.
// The renderer picks up to setLightsPerObject most influential lights per object (instance) on the CPU and passes their indices to the shader
struct PointLight {
    Vec3 position;
    f32 range = 6.0f;   // becomes 0 at this distance (meters)
    Vec3 color{1, 1, 1}; // linear color × intensity
    // Spot light (optional): the light only reaches the inside of a cone around direction, fading between innerAngle and outerAngle (half angles, radians,
    // under pi / 2). outerAngle 0 = a point light. Like point lights it casts no shadows. cookie is a bindless texture index (render/Sprites.h SpriteTextures,
    // premultiplied alpha is not used) whose rgb colors the light across the cone, the image's top row toward direction's up (0 = none)
    Vec3 direction{0, -1, 0}; // unit vector the cone points along
    f32 outerAngle = 0.0f;
    f32 innerAngle = 0.0f;
    u32 cookie = 0;
    // Casts shadows (needs ShadowSettings::localSlots > 0): a spot light takes one tile of the local shadow atlas, a point light six (cube faces). The nearest lights in
    // front of the camera get tiles first; the rest are lit without shadows
    bool castShadow = false;
    // Soft shadow edges: the light's radius in meters (0 = the plain 4x4 filter). The penumbra widens with the distance between blocker and receiver (PCSS: blocker search, then a
    // disk filter), a cost of about 8 + 12 shadow map reads per lit pixel instead of 4
    f32 shadowSize = 0.0f;
    // Area light: a rectangle of areaWidth x areaHeight meters centered on position, lighting the side direction points to (outerAngle stays 0). areaRight is
    // the width's axis (made perpendicular to direction). Both sizes above 0 turn it on. range counts from the rectangle, color is as for a point light.
    // With castShadow it casts a point light's shadows from its center
    f32 areaWidth = 0.0f, areaHeight = 0.0f;
    Vec3 areaRight{1, 0, 0};
};
inline constexpr u32 kMaxPointLights = 255;      // per frame (8-bit index, beyond this from the front)
inline constexpr u32 kMaxForwardPlusLights = 16384; // per frame while Forward+ is on, ForwardPlusSettings::maxLights picks the real limit (the cluster lists use 32-bit indices)
inline constexpr u32 kMaxLightsPerObject = 8;    // 8 indices per instance (8 bytes)
inline constexpr u32 kInstancePickBytes = 12;    // per instance on the GPU: 8 point light indices (0xFF = end), u32 reflection probe (cube + 1, 0 = sky)

// Forward+ (Renderer::setForwardPlus). Cluster grid: tilePx × tilePx pixel tiles of the scene target × slices depth slices (slice 0 from the camera,
// then exponential from zNear to zFar, the last one open ended). At most maxPerCluster lights are kept per cluster, in light table order
struct ForwardPlusSettings {
    bool enabled = false;   // always light through the clusters (where supported)
    bool automatic = false; // with enabled false: light through the clusters only in frames with more than autoLights lights (leaves below 90% of it)
    u32 autoLights = 64;    // threshold of automatic
    u32 maxLights = 4096;   // lights used per frame, 1..kMaxForwardPlusLights; the rest are dropped (a warning is logged once)
    u32 maxPerCluster = 32; // 4..256. A cluster with more lights loses the later ones
    u32 tilePx = 64;        // 16..256
    u32 slices = 24;        // 1..64
    f32 zNear = 0.1f;       // view depth of the first slice edge (meters)
    f32 zFar = 200.0f;      // view depth where the slices stop shrinking in size (meters)
};

// Sun shadows (CSM, docs/ROADMAP.md stage 2 "Shadows"): splits up to distance in front of the camera into 1~4 cascades with a size² shadow map each.
// More cascades give sharper shadows over a longer distance, at one more depth pass and size² × 4 bytes each.
// Spot and point lights cast shadows only when PointLight::castShadow is set and localSlots > 0 (a separate atlas, below)
struct ShadowSettings {
    bool enabled = true;
    u32 cascades = 2;     // 1..4 (3 and 4 sit in a 2×2 atlas of 2 size × 2 size)
    u32 size = 1024;      // shadow map size of one cascade (512..4096)
    f32 distance = 40.0f; // shadows up to this distance (meters) from the camera (fading over the last 10%)
    u32 localSlots = 0;   // tiles of the local light shadow atlas (0 = no spot/point shadows, no cost); a spot light needs 1, a point light 6. 0..kMaxLocalShadowSlots
    u32 localSize = 512;  // size of one tile (128..2048); the atlas is 4 tiles wide. Not available on WebGPU (no shadows from local lights there)
    f32 sunSoftness = 0.0f; // soft sun shadow edges: the sun's angular radius in degrees (0 = the plain filter, about 1.5 looks soft). Penumbra grows with the distance to the blocker (PCSS), about +12 shadow reads per pixel in shadowed areas
    // The three below are off (or unused) by default: 1 and 2 cascades look as before
    f32 cascadeBlend = 0.0f;   // 0 = one cascade switches to the next at a line; else this fraction of each cascade's depth range crossfades into the next (0..0.5, about 0.15), one more lookup there
    f32 splitLambda = 0.8f;    // 3 and 4 cascades only: where they split, 0 = evenly, 1 = logarithmically (short cascades near the camera). 2 cascades always split at a quarter of the distance
    bool smoothFilter = false; // hard shadows (sunSoftness 0) read 6×6 texels with a tent weight instead of 4×4: smoother edges that crawl less, 9 gathers instead of 4
};
inline constexpr u32 kMaxShadowCascades = 4;
inline constexpr u32 kMaxLocalShadowSlots = 24;

// Virtual sun shadows (Renderer::setVirtualShadows): sharp sun shadows from a large virtual map of which only a few pages exist
struct VirtualShadowSettings {
    bool enabled = false;
    f32 texel = 0.006f; // meters per shadow texel of the finest level; level l has texel × 2^l
    u32 levels = 4;     // 1..6 clipmap levels: the last reaches ShadowSettings::distance, each one before half as far
    u32 pages = 64;     // most pages kept, 1..256 (512² each: 1 MB of video memory a page). Pages once made stay until shutdown
};
// Of the last view drawn with virtual shadows
struct VirtualShadowStats {
    u32 needed = 0;   // pages the view wants
    u32 drawn = 0;    // of them drawn this frame (the rest came from the cache)
    u32 missing = 0;  // wanted but the pool was full
    u32 resident = 0; // pages made so far
};

// Post-processing (shaders/Post.hlsl): the host fills in its scene environment's values.
// View values, unrelated to determinism. The scene is drawn in HDR (linear) and one uber pass tone maps it to the back buffer
struct PostParams {
    bool toneMapping = true; // false: linear values are only clamped to sRGB (reflection probe baking). Bloom/LUT/effects are off too
    bool punchy = true;      // AgX "Punchy" look: more contrast and saturation than the flat base look
    bool neutral = false;    // with toneMapping: no AgX. Colors up to 1 stay as they are (toon colors as painted), brighter ones keep their hue and
                             // go to white; exposure, brightness, bloom, LUT, color blindness, FXAA, lens effects and HDR output work as with AgX
    f32 exposure = 0.0f;     // EV (2x = +1)
    u32 lut = 0;             // color grading LUT (createLut index, 0 = none)
    f32 bloomIntensity = 0.25f; // 0 = skip the bloom pass
    f32 bloomThreshold = 1.0f;  // only light brighter than this (linear, before exposure)
    Vec3 bloomTint{1.0f, 1.0f, 1.0f};
    f32 vignette = 0.0f;           // 0..1 darken edges
    f32 vignetteSmoothness = 0.5f; // start radius 0..1
    f32 grain = 0.0f;              // film grain 0..1
    f32 chromaticAberration = 0.0f; // chromatic aberration (fraction of region size, 0.01 = 1% at the edge)
    // Automatic exposure (shaders/AutoExposure.hlsl): the renderer meters the scene and brightens or darkens it toward the level of an ordinary daylight scene, like an eye
    // getting used to the light. exposure above stays on top of it (compensation). Main view only (every split screen view its own), not
    // drawToTarget, and only where autoExposureSupported(). It adapts with FrameParams::time: a view starts at its target, and holds its
    // exposure while the time stands still
    bool autoExposure = false;
    f32 autoExposureMin = -3.0f, autoExposureMax = 3.0f; // the automatic part stays between these (EV)
    f32 autoExposureSpeedBright = 3.0f; // how fast it follows when the scene gets brighter (1/s: about 63% of the way in 1 / speed seconds)
    f32 autoExposureSpeedDark = 1.0f;   // and darker
    f32 autoExposureLow = 0.1f, autoExposureHigh = 0.9f; // meters only between these shares of the picture, from dark to bright (0..1)
};

// Player settings: disabling effects, brightness, color blindness correction. Applied before scene values
enum class ColorBlindMode : u8 { Off, Protanopia, Deuteranopia, Tritanopia };
struct PostOptions {
    bool bloom = true;
    bool antiAliasing = true; // FXAA (inside the uber pass)
    bool filmGrain = true;
    bool chromaticAberration = true;
    f32 brightness = 1.0f; // multiplied into exposure
    ColorBlindMode colorBlind = ColorBlindMode::Off; // layered on top of the LUT (the CPU combines them into one LUT)
};
inline constexpr u32 kLutSize = 32;

// HDR output (Renderer::setHdrOutput): on a display that has it switched on, bright light goes above the white of the picture and the UI. The picture itself
// stays the graded SDR one (tone mapping, LUT, vignette); only its highlights are spread over the display's extra range (shaders/Post.hlsl)
struct HdrOutput {
    bool on = false;          // used while the display takes it (hdrAvailable), otherwise the ordinary output stays: safe to leave on
    f32 paperWhite = 200.0f;  // how bright white is, nits (80-1000). SDR content on an HDR desktop is around 200
    f32 uiWhite = 0.0f;       // the white of the UI (drawUi), nits. 0 = paperWhite
    f32 peak = 0.0f;          // the brightest highlights, nits. 0 = what the display says it can (1000 if it says nothing)
    bool simulate = false;    // tests: HDR10 values in the ordinary 8-bit window, on any display (requestDisplayCapture reads them)
};

// How a reduced 3D picture (dynamic resolution, setRenderScale) is brought back to the window's resolution.
// Bilinear: stretch and sharpen (FXAA as usual). Edge: follows edges (12 reads per pixel); meant to go with TAA, which then also runs on the reduced picture
// (no FXAA or sharpening in this mode). Temporal: builds the full resolution picture out of
// jittered frames, the closest to a native picture; it replaces TAA while chosen (also at scale 1), needs what TAA needs (taaSupported, else Bilinear).
// Edge and Temporal also sample textures finer to match the output
enum class Upscaler : u8 { Bilinear, Edge, Temporal };

// Dynamic resolution (docs/ROADMAP.md stage 2 "Dynamic resolution"): the main view 3D is drawn into a reduced area of the HDR target and the uber pass upscales it to native resolution
// (bilinear + contrast adaptive sharpening). UI is always native resolution. The controller lowers the scale when GPU frame time exceeds budgetMs
// and raises it slowly up to maxScale when there's headroom. Offscreen (drawToTarget) and view modes are always 1
struct ResolutionSettings {
    bool dynamic = false;  // project setting dynamicResolution (fixed at maxScale when off)
    f32 minScale = 0.5f;   // project setting dynamicResolutionMinScale
    f32 maxScale = 1.0f;   // player setting render scale (setRenderScale)
    f32 budgetMs = 8.0f;   // sum of the project GPU budget
    f32 sharpness = 0.5f;  // sharpening when reduced 0..1
    Upscaler upscaler = Upscaler::Bilinear; // setUpscaler
}; // side length of the color grading LUT (.cube files are resampled to this size)

inline constexpr u32 kMaxViews = 4; // views in one frame (Renderer::nextView)

// A sky worked out from the sun (FrameParams::proceduralSky): blue by day, red at sunrise and sunset, dark at night. Off by default. While it is on and
// there is no sky HDRI (FrameParams::environment == 0), it is the background and it lights the scene: the ambient light and the environment reflections
// follow sunDirection and sunColor, so a time of day needs nothing baked. skyColor is then unused and groundColor is the ground below the horizon
struct ProceduralSky {
    bool enabled = false;
    f32 intensity = 1.0f;          // brightness of the sky and of the light it gives
    f32 haze = 1.0f;               // dust and moisture: 0 clear deep blue, 1 an ordinary day, up to 10 milky
    f32 sunDiskSize = 0.53f;       // degrees across (the real sun), 0 = no disk
    f32 sunDiskBrightness = 20.0f; // of the disk, times sunColor
    bool fog = true;               // the distance fog takes the sky's color at the horizon instead of fogColor
};

// The sky's light (linear) from a direction, without the sun disk: what the shader draws and what lights the scene. All vectors may have any length
Vec3 proceduralSkyColor(const ProceduralSky& sky, Vec3 sunDirection, Vec3 sunColor, Vec3 groundColor, Vec3 direction);

struct FrameParams {
    Viewport viewport;
    Mat4 viewProj;
    Vec3 cameraPos;
    Vec3 cameraForward{0.0f, 0.0f, 1.0f}; // view direction (sprite order; also handy for a sound listener)
    Vec3 sunDirection{0.4f, 0.8f, 0.3f}; // direction toward the sun (the renderer normalizes it)
    Vec3 sunColor{1.0f, 0.95f, 0.85f};
    Vec3 skyColor{0.18f, 0.36f, 0.85f}; // linear color space; without an environment also the sky overhead
    Vec3 groundColor{0.20f, 0.17f, 0.14f};
    Vec3 fogColor{0.55f, 0.70f, 0.95f}; // also the background clear color and, without an environment, the sky at the horizon
    f32 fogDensity = 0.003f;
    // Height fog (same color): density heightFogDensity at heightFogBase (world y), thinning by exp(-falloff * (y - base)) above it and
    // thickening below, integrated along the view ray. Pools in hollows and channels. 0 = off. Max opacity keeps far lights readable
    f32 heightFogDensity = 0.0f;
    f32 heightFogBase = 0.0f;
    f32 heightFogFalloff = 0.5f;
    f32 heightFogMaxOpacity = 0.92f;
    // Probe global illumination in this box for the frame, in place of Renderer::setProbeGi's box and strength and on even when that is off (half sizes above 0;
    // applyGiVolumes picks one of a scene's). The first view's counts. When the box changes, its probes start empty: the light fades in over about half a second
    Vec3 giCenter{}, giHalfExtent{};
    f32 giIntensity = 1.0f;
    // Blends the whole screen toward this color (linear) (screen flashes). 0 = none
    Vec3 tintColor{1.0f, 1.0f, 1.0f};
    f32 tintAmount = 0.0f;
    DebugView debugView = DebugView::None; // editor view mode
    // Tints the pixels of one material (Renderer::createMaterial index) so a tool can show where it is used (Look Dev [Materials]). kNoHighlight = none
    u32 highlightMaterial = kNoHighlight;
    // View time (seconds, wind sway). Graphics regression tests keep it at 0
    f32 time = 0.0f;
    Vec3 windDirection{1.0f, 0.0f, 0.3f}; // horizontal direction (the renderer normalizes it)
    f32 windStrength = 1.0f;              // multiplied into material windStrength (0 = no wind)
    // Sky HDRI (Renderer::createEnvironment index, 0 = none: sky/ground color gradient and fog color background). If present, the skybox is drawn and
    // ambient (SH) and reflections (cube mips = roughness) are read from that HDRI. Intensity multiplies sky/ambient/reflections, rotation is about the y axis (radians)
    u32 environment = 0;
    f32 environmentIntensity = 1.0f;
    f32 environmentRotation = 0.0f;
    ProceduralSky proceduralSky; // used while environment is 0
    // Reflection probes (caller's memory, read only during beginFrame/drawToTarget). Beyond kMaxReflectionProbes, from the front
    const ReflectionProbe* probes = nullptr;
    u32 probeCount = 0;
    // Point lights (caller's memory, read during the frame). Beyond kMaxPointLights, from the front
    const PointLight* lights = nullptr;
    u32 lightCount = 0;
    // Water ripples (caller's memory, read only during beginFrame/drawToTarget)
    const Ripple* ripples = nullptr;
    u32 rippleCount = 0;
    // Water areas (caller's memory, read only during beginFrame/drawToTarget)
    const WaterArea* waterAreas = nullptr;
    u32 waterAreaCount = 0;
    // Planar reflection: the solid scene (no translucents, sprites, particles, shadows or screen effects) is drawn a second time at half
    // resolution, mirrored at world height reflectionHeight, and water surfaces near that height show it. Main view only, only while a water
    // mesh is in the frustum and the camera is above the height, quality level High. Costs one more scene pass
    bool planarReflection = false;
    f32 reflectionHeight = 0.0f;
    PostParams post; // not used in view modes (colors as is)
    // The caller's own, from the code that sets the camera to the code that draws the scene (MealKit: the running cutscene). The renderer doesn't look at it
    const void* staging = nullptr;
};

// Environment baked from a sky HDRI (render::EnvironmentMap, cubes in RGB9E5, faces +X −X +Y −Y +Z −Z in order). createEnvironment uploads it to the GPU
struct EnvironmentData {
    f32 sh[9][3] = {}; // ambient color = Σ sh[i] · Y_i(n)
    u32 skySize = 0;
    const u32* sky = nullptr; // skySize² per face
    u32 reflectSize = 0, reflectMips = 0;
    const u32* reflect = nullptr; // per face from mip 0
};

// Runs body over [0, count) split into ranges of at least minChunk, possibly on several threads, and returns when all are done.
// Results must not depend on the split (culling writes one flag per index)
using ParallelFor = void (*)(u32 count, u32 minChunk, const std::function<void(u32 begin, u32 end)>& body);
// Rebuilds a pipeline from new bytecode (shader hot reload). false keeps the previous pipeline. Call outside a frame
using ShaderApply = std::function<bool(const mkrhi::ShaderCode& vs, const mkrhi::ShaderCode& ps)>;
// Called by init once per pipeline: its source in shaders/ (file, entry points, defines like "LIGHTING_MODEL=1 -D SKINNED=1", empty if none)
using ShaderReloadAdd = std::function<void(const char* file, const char* vsEntry, const char* psEntry, const char* defines, ShaderApply apply)>;
// VertexOffsets (Mesh.h) of a mesh's first vertices in the form the vertex shader reads (Forward.hlsl vertexOffset): 16 bytes, then 12 per vertex
struct PackedOffsets {
    std::vector<u32> words;
    f32 reach = 0.0f; // the largest move (m), for culling
    mutable u64 frame = 0;    // Renderer: the frame it was uploaded in, and where to
    mutable u32 uploaded = 0;
    bool empty() const { return words.empty(); }
};
// previous: the same vertices last frame (velocity of TAA and motion blur), or null. Reuses out's memory
void packVertexOffsets(const VertexOffset* offsets, u32 count, const VertexOffset* previous, PackedOffsets& out);

// Receives a back buffer capture (requestCapture) at endFrame
using CaptureFn = void (*)(const Image& image, void* user);

struct RendererDesc {
    void* window = nullptr; // native window handle (HWND on Windows, mkrhi::XlibWindow* on Linux: X11 or Wayland)
    u32 width = 0;
    u32 height = 0;
    bool vsync = true;
    bool debugLayer = false;
    void (*beforeDeviceCreate)(bool dx12) = nullptr; // mkrhi::DeviceDesc::beforeDeviceCreate (GPU capture tools)
    std::string pipelineCache; // mkrhi::DeviceDesc::pipelineCache (user folder; empty = off)
    bool debugViews = false; // builds the DebugView pipelines (editor view modes); without them only DebugView::None is supported
    ParallelFor parallelFor = nullptr; // culling workers; serial if null
    ShaderReloadAdd shaderReload; // optional hot reload hook
};

// GPU inspection is done by the RHI backend (min-spec check without a window)
using GpuInfo = mkrhi::GpuInfo;
using mkrhi::gpuMinimumError;
using mkrhi::queryGpu;

// GPU passes: sections that split frame GPU time for measurement (per-pass GPU budgets).
// Passes not yet present (shadow/post/VFX) start being measured by the renderer when those features arrive (0 until then)
// One static mesh's instances for Renderer::cullOnGpu (DrawList::submit)
struct GpuCullMesh {
    MeshId mesh;
    const InstanceData* instances;
    u32 count;
};
// What the last GPU culling pass did: instances tested, drawn (inside the frustum and not hidden), meshes drawn indirectly, instances inside
// the frustum (inside - drawn = hidden behind other things)
struct GpuCullStats {
    u32 tested = 0, drawn = 0, meshes = 0, inside = 0;
};

enum class GpuPass : u8 { Opaque, Shadow, Post, Vfx, Ui, LightCull, Count };
inline constexpr u32 kGpuPassCount = static_cast<u32>(GpuPass::Count);
const char* gpuPassName(GpuPass pass); // "opaque", "shadow", ... (reports/logs, English)

struct RenderStats {
    u32 drawCalls = 0;
    u32 instances = 0;
    u32 culled = 0; // instances dropped for being outside the frustum (DrawList::submit)
    // GPU time (timestamps): values from the most recent frame the GPU finished, so 2 frames late. Unknown if gpuValid is false
    bool gpuValid = false;
    f32 gpuFrameMs = 0.0f;
    f32 gpuPassMs[kGpuPassCount] = {};
    f32 waitMs = 0.0f;          // of the time since the last beginFrame, how long the processor stood waiting for the GPU or the screen
    f32 resolutionScale = 1.0f; // main view 3D scale this frame (dynamic resolution)
};

// One 2D UI rectangle (112 bytes like HLSL UiQuad, shaders/Ui.hlsl). Coordinates in back buffer pixels.
struct UiQuad {
    f32 rect[4] = {};                    // x, y, w, h (box before rotation)
    f32 clip[4] = {-1e9f, -1e9f, 1e9f, 1e9f}; // x0, y0, x1, y1 (nothing drawn outside)
    f32 radii[4] = {};                   // top left, top right, bottom right, bottom left
    f32 uv[4] = {};                      // atlas u0, v0, u1, v1 (images/text); the whole part of u is the page
    f32 gradient[4] = {};                // linear: start xy, end xy / radial: center xy, radius xy (box 0..1 coordinates)
    u32 color0 = 0;                      // sRGB RGBA8 (rgba()), straight alpha
    u32 color1 = 0;
    u32 strokeColor = 0;
    u32 flags = 0; // kUiShape/Image/Glyph/Shadow | kUiInvert | kUiLinear/kUiRadial | bits 6-15: the mask it shows through, quads[n - 1] (mkui/Ui.h kQuadMask) | kUiAdd/kUiMultiply/kUiScreen | bits 18-31: shear
    f32 strokeWidth = 0.0f;
    f32 rotation = 0.0f; // radians, around the box center
    f32 softness = 0.0f; // shadow blur (pixels)
    f32 sdfScale = 0.0f; // text: screen pixels per SDF value unit
};
static_assert(sizeof(UiQuad) == 112, "UiQuad must match the HLSL layout");

inline constexpr u32 kUiShape = 0, kUiImage = 1, kUiGlyph = 2, kUiShadow = 3;
// mkui "backdropBlur": what is drawn so far, blurred by softness, in the box. mkui "blur": the quads up to the matching kUiLayer | kUiLayerEnd go into
// a layer of their own, which the end blurs by its softness and draws. color1's alpha says how much (mkui/Ui.h, kQuadBackdrop and kQuadLayer)
inline constexpr u32 kUiBackdrop = 5, kUiLayer = 6, kUiLayerEnd = 1u << 4, kUiKinds = 0x7, kUiMaxLayers = 3;
inline constexpr u32 kUiInvert = 1u << 3; // turns what is behind to its negative instead of covering it (mkui "blend invert")
inline constexpr u32 kUiLinear = 1u << 4, kUiRadial = 2u << 4;
inline constexpr u32 kUiAdd = 1u << 16, kUiMultiply = 2u << 16, kUiScreen = 3u << 16; // mkui "blend add", "blend multiply", "blend screen"
inline constexpr u32 kUiBlendMask = kUiInvert | kUiScreen;

inline constexpr u32 kMaxPhotoSide = 8192; // pixels (Renderer::requestPhoto)

enum class UiAtlas : u8 { Glyphs, Images }; // glyph SDF (1 byte), UI images (RGBA 4 bytes)
inline constexpr u32 kUiAtlasSize = 2048; // of a page
inline constexpr u32 kUiMaxAtlasPages = 4;

// Forward renderer (on top of the RHI, doesn't call graphics APIs directly). Processes 2 frames concurrently, and per-frame data
// is written to the RHI upload ring. On integrated graphics (UMA) the upload memory is the memory the GPU reads, so there's no copy at all.
// The pixel the inspector read (Renderer::inspectPixel). linear is the HDR scene color before post (linear, not clamped: bright lights go
// over 1); exposure is the scale post multiplies it by (2^EV x brightness, without PostParams::autoExposure's factor, which stays on the GPU); srgb is the final output pixel (what the screen shows,
// including anything drawn over the scene on the main view). valid is false until a read succeeds
struct PixelInspect {
    bool valid = false;
    u32 x = 0, y = 0; // the pixel asked for
    f32 linear[3] = {};
    f32 exposure = 1.0f;
    u8 srgb[3] = {};
};
// R11G11B10F (the HDR targets' format, red in the low bits) to floats. Negative values don't exist in it
void unpackR11G11B10F(u32 packed, f32 out[3]);

class Renderer {
public:
    Renderer() = default;
    ~Renderer();
    Renderer(const Renderer&) = delete;
    Renderer& operator=(const Renderer&) = delete;

    bool init(const RendererDesc& desc);
    void shutdown();
    void resize(u32 width, u32 height);
    bool setWindow(void* window, u32 width, u32 height); // mkrhi::Device::setWindow (Android's window comes and goes)

    MeshId createMesh(const MeshData& mesh);
    // New contents for an existing mesh (same id; old buffers deleted after waiting for the GPU). Outside a frame (editor terrain brushes)
    void replaceMesh(MeshId id, const MeshData& mesh);
    // Referenced by vertex material indices. Index 0 is default white (created by init)
    u32 createMaterial(const MaterialData& material);
    // New values for an existing material (the table is uploaded every frame, so it shows from the next frame): material editors
    void updateMaterial(u32 index, const MaterialData& material);
    // Project surface shaders (shaders/Surface.hlsli). ps = the Forward.hlsl PSMain variant of each lighting model, compiled with
    // the project's surf() and MK_SURFACE (cmake mkrender_surface_shader). The bytes are copied. 0 = failed
    u32 createSurfaceShader(const mkrhi::ShaderCode (&ps)[kLightingModelCount], const SurfaceVertexCode* vertex = nullptr);
    // Hot reload: new bytecode for an existing id. false = a pipeline couldn't be built (the old one stays)
    bool updateSurfaceShader(u32 surface, const mkrhi::ShaderCode (&ps)[kLightingModelCount], const SurfaceVertexCode* vertex = nullptr);
    // Room for this many GPU particles (0 = failed, or not supported). Outside a frame, like destroying (which waits for the GPU: keep them for reuse)
    // graph: for emitters with a node graph (GpuParticlesDraw::graph), which need more room and another shader; others can use it as well
    u32 createGpuParticles(u32 capacity, bool graph = false);
    void destroyGpuParticles(u32 buffer);
    bool gpuParticlesSupported() const; // needs compute and a readable scene depth: not on WebGPU
    // Steps and draws them (DrawList::submit, after the other particles)
    void drawGpuParticles(const GpuParticlesDraw* draws, u32 count);
    // Project particle shaders (shaders/ParticleSurface.hlsli). ps = ParticleLook.hlsl PSLook compiled with the project's surfParticle() (cmake
    // mkrender_particle_shader). 0 = failed
    u32 createParticleShader(const mkrhi::ShaderCode& ps);
    bool updateParticleShader(u32 shader, const mkrhi::ShaderCode& ps);
    // Draws a material with a surface shader (0 = back to the built-in). Ignored for terrain and blended (water, magic) materials
    void setMaterialSurface(u32 material, u32 surface);
    // The values a surface shader reads as input.params (MK_SURFACE_PARAMS, shaders/Surface.hlsli): 4 float4 per material
    void setMaterialSurfaceParams(u32 material, const f32 (&values)[kSurfaceParamFloats]);
    // Texture with mips (render/TextureCache.h). The bindless index read by shaders
    u32 createTexture(const mkrhi::TextureInit& init);
    // Deletes a texture createTexture made, by its index (outside a frame, waits for the GPU). Nothing may draw with the index
    // afterwards: a later texture gets it
    void destroyTexture(u32 index);
    // Mesh local bounding sphere (createMesh computes it from vertices). Radius 0 for missing meshes
    BoundingSphere meshBounds(MeshId mesh) const;
    // An alpha mask or dissolve material in the mesh (DrawList::submit draws these buckets last)
    bool meshAlphaClip(MeshId mesh) const;
    // A kMaterialBlend material in the mesh: it has a see-through part, which DrawList::submit draws after everything solid, back to front. Never in a view
    // mode, which draws all of a mesh as solid. meshBlendDraws: how many draw calls that part takes (a double-sided material two)
    bool meshBlend(MeshId mesh) const;
    u32 meshBlendDraws(MeshId mesh) const;
    bool meshSolid(MeshId mesh) const; // the mesh has a solid part too (other materials, or lit see-through ones that are opaque in places)
    bool meshWater(MeshId mesh) const; // a kMaterialWater material in the (static) mesh
    Vec3 cameraPos() const; // this frame's FrameParams::cameraPos (front-to-back order)
    Vec3 cameraForward() const; // this frame's FrameParams::cameraForward (sprite back-to-front order)
    // Frustum of this frame's viewProj (made by beginFrame). DrawList::submit filters instances with it
    const Frustum& frustum() const;
    const Mat4& viewProj() const; // of the view being drawn (occlusion culling)
    void addCulled(u32 count); // for stats (DrawList::submit)

    // Opt-in (off by default, nothing changes while off): the main view's static instances are culled by compute passes, which write a compacted
    // instance list and the arguments of one indirect draw per mesh; the picture is the CPU path's. occlusion: instances hidden behind what is
    // drawn are left out too (two rounds a frame against a depth pyramid, shaders/GpuCull.hlsl), without `occluder` boxes and without popping.
    // Still drawn the CPU way: skinned, translucent and water meshes, meshes with a surface shader, everything while a view mode is on, the planar
    // reflection, offscreen views and shadows. Every instance of a GPU culled mesh is uploaded each frame (64 bytes, +12 with point lights or
    // probes), so more of the upload ring is used; RenderStats::instances counts them all. Pays off with many instances or much hidden; a small
    // open scene gets slower. Shader hot reload does not rebuild the culled path's pipelines. Not on WebGPU
    void setGpuCulling(bool enabled, bool occlusion = true);
    bool gpuOcclusionCulling() const; // on and supported
    bool gpuCullingSupported() const;
    // Waits for the GPU and reads the last culling pass's counts back (tests, statistics overlays that accept the stall): outside a frame only
    GpuCullStats gpuCullStats();
    // For DrawList::submit: whether the mesh's instances may go to the GPU now, the culling pass itself (before the first draw of the view;
    // false = didn't run, draw them as usual; meshes in ascending MeshId), then each mesh's draw
    bool gpuCulls(MeshId mesh) const;
    bool cullOnGpu(const GpuCullMesh* meshes, u32 count);
    void drawGpuCulled(MeshId mesh);
    void finishGpuCulling(); // after the last solid static mesh: the second round of occlusion culling (nothing without it)

    // Uploads a sky HDRI environment to the GPU and returns an index (FrameParams::environment). Not deleted: the user (ModelCache) reuses the index for the same HDRI
    u32 createEnvironment(const EnvironmentData& data);
    // Uploads a reflection probe cube (render::ProbeMap: RGB9E5, per face from mip 0) and returns an index (ReflectionProbe::id). Not deleted
    u32 createProbe(u32 size, u32 mips, const u32* reflect);
    // Lighting model. All pipelines are prebuilt by init, so it switches immediately
    void setLightingModel(LightingModel model);
    // Physically based shading of the PBR lighting model (off by default; Toon and Unlit don't change): Disney diffuse instead of the wrapped one,
    // specular highlights with multiple scattering energy, height-correlated visibility and antialiasing, and each material's ambient occlusion map
    // and clear coat (MaterialData). The picture changes: rough metals keep their brightness, the shaded side of objects gets darker
    void setPhysicalShading(bool enabled);
    LightingModel lightingModel() const;
    // Toon ramp: colors from the left (dark side) → right (lit side) of a horizontal image multiplied into diffuse lighting (only the first row is used). nullptr = default 3 steps
    void setToonRamp(const Image* ramp);
    // Hatching (Toon lighting only, no extra pass: a few instructions in the Toon pixel shader, off costs one branch): screen space diagonal lines over the dark steps of the toon ramp,
    // so shadows look drawn. The lines follow the ramp value of the diffuse lighting (sun and ambient): below threshold one direction of lines, below half of it a cross hatch.
    // spacingPx is the distance between lines in pixels (2..32), strength 0..1 how dark a line is (0 = off), threshold the ramp value (0..1) under which lines appear.
    // Takes effect from the next frame
    void setHatching(bool enabled, f32 spacingPx = 4.0f, f32 strength = 0.7f, f32 threshold = 0.6f);
    // Point lights used per object (project setting pointLightsPerObject, 1..kMaxLightsPerObject, default 4)
    void setLightsPerObject(u32 count);
    // Opt-in (off by default, no cost when off): the scene pass stores its depth and particles with a fade distance
    // (kParticleSoftShift) fade out where they meet a surface. Takes effect from the next frame's scene pass. Not on WebGPU yet
    void setSoftParticles(bool enabled);
    bool softParticlesSupported() const; // false on a backend that can't read the scene depth (WebGPU): setSoftParticles then does nothing
    // Opt-in (off by default, no cost when off): decals (render::Decal). Keeps the scene pass's depth like soft particles do, plus one draw call and one
    // box per decal. Takes effect from the next frame's scene pass; drawDecals does nothing while it is off
    void setDecals(bool enabled);
    bool decalsSupported() const; // same condition as softParticlesSupported()
    // Quality level for the player's graphics preset (the settings screen): 2 = High, every feature as set (the default: nothing changes), 1 = Medium, 0 = Low.
    // The setters keep their values; each frame runs with the opt-in features cut down. Medium: volumetric fog, depth of field and motion blur off, the hemisphere
    // ambient occlusion instead of GTAO, hard shadow edges (sun and local lights). Low also: TAA, ambient occlusion, contact shadows and light shafts off, no
    // local light shadows, half size shadow maps. Cheap features of the art style (decals, outline, hatching, bloom, soft particles) stay at every level
    void setQualityLevel(u32 level);
    u32 qualityLevel() const;
    // Opt-in (off by default, no cost when off): global illumination, the light that surfaces throw on each other, from light probes (shaders/ProbeGi.hlsl). Surfaces take
    // their ambient light from the eight probes around them instead of the sky, so colored walls tint their surroundings, a room is as dark as its windows leave it, and a lamp
    // or a shining surface lights what it can't reach directly. Nothing is baked: a probe remembers the surfaces it sees, they are lit again within a few frames when the sun, a
    // light or the sky changes, and only probes that see something move are drawn again. Probes inside walls or under the ground are left out. A still scene costs nothing but the
    // reading. All lighting models take it (Toon too). Characters (skinned meshes), see-through parts and water are lit by it but throw no light, and neither do the
    // colors a surface shader makes (its material's base color and emissive count). Needs compute and the scene depth, not in browsers. Off at the Medium and Low quality levels.
    //
    // setDynamicGi: around the camera, nothing to place. Four grids of 8 x 6 x 8 probes, each with twice the spacing of the one before, move with the camera up to distance
    // meters away (12-240; the probes near the camera are distance / 24 apart: 2 m at 48). Takes the place of setProbeGi and of a frame's volume (FrameParams::giCenter).
    // About 32 MB of graphics memory and a 2048 shadow map
    void setDynamicGi(bool enabled, f32 distance = 48.0f, f32 intensity = 1.0f);
    // setProbeGi: one grid of 8 x 6 x 8 probes that fills a box around center (half sizes halfExtent), for one room or a small level. Outside the box the light fades into the
    // sky's over one probe spacing.
    // probesPerFrame: for both, how many probes are drawn again in a frame while something moves (1-16, six small views each; a new place fills with at least 8). blend: for both,
    // how much of the new light a probe takes per turn (0.02-1)
    void setProbeGi(bool enabled, Vec3 center = {}, Vec3 halfExtent = {4.0f, 2.0f, 4.0f}, u32 probesPerFrame = 2, f32 intensity = 1.0f, f32 blend = 0.5f);
    bool probeGiSupported() const;
    f32 probeFaceRatio() const; // above 0 while the instances of a probe's faces are culled: the smallest radius / distance that counts (cullViews)
    void noteMainList(const DrawList& list); // DrawList::submit: remembers the main view's list for the probes
    void updateProbeGi();                    // beginOverlay: draws and lights probes (internal)
    // Opt-in (off by default, no cost when off): volumetric fog (shaders/Fog.hlsl), a froxel volume of 160 x 90 columns and 32 exponential depth slices across the main
    // view (a fixed size, packed into one 2D atlas: the RHI has no 3D textures). A compute pass before the scene pass marches every column (density, the sun through its
    // shadow cascades with a Henyey-Greenstein phase, a sky ambient term, point and spot lights without their shadows); a fullscreen draw after the opaque 3D blends it over
    // the scene at each pixel's depth (sky counts as maxDistance). density = extinction per meter (0.01..0.05 is light haze), anisotropy -0.95..0.95 (forward scattering
    // makes shafts toward the sun), heightFalloff thins the fog above baseHeight by exp(-falloff * (y - base)) (0 = uniform), ambient scales the sky color's share,
    // intensity scales everything scattered in. It adds to the classic exponential fog, so keep that thin. Transparent draws, sprites and particles after the composite
    // aren't touched by it. Skipped on WebGPU-like backends without compute (volumetricFogSupported()). About +0.4 ms at 720p. Takes effect from the next frame
    void setVolumetricFog(bool enabled, f32 density = 0.02f, f32 anisotropy = 0.5f, f32 maxDistance = 60.0f, f32 heightFalloff = 0.0f, f32 ambient = 0.15f,
                          f32 intensity = 1.0f, f32 baseHeight = 0.0f);
    bool volumetricFogSupported() const;
    // Opt-in (off by default, no cost when off): camera motion blur (shaders/MotionBlur.hlsl). Uses the velocity pass TAA uses (so it costs that pass too when TAA is
    // off): the screen motion since the last frame, camera motion only (objects moving on their own are not blurred, and a character that follows the camera stays
    // sharp). 12 taps along each pixel's motion, shutter (0..2) is the fraction of the motion blurred (0.5 = a 180 degree shutter), at most maxBlurPx long. Runs last,
    // after TAA and depth of field. Skipped while dynamic resolution scales the scene or a view mode is on. About +0.3 ms at 720p while the camera moves. Takes effect from the next frame
    void setMotionBlur(bool enabled, f32 shutter = 0.5f, f32 maxBlurPx = 20.0f);
    bool motionBlurSupported() const; // same condition as softParticlesSupported()

    // Screen space reflections (default off): the main view's opaque surfaces (not skinned or translucent meshes) reflect what is on screen. A normal / roughness / metalness
    // prepass (the opaque meshes drawn again, 8 bit target), a depth buffer march (32 steps, 4 bisection steps) along the reflected view ray, and a composite that blends the color at
    // the hit over the surface by a Fresnel weight (less for rough surfaces, fading near the screen edge). The environment reflection stays under it wherever the ray finds nothing.
    // intensity 0..2, maxDistance (m) 2..100, maxRoughness: the roughest surface that reflects (0.05..1). Runs before TAA, so the later passes see the reflections. Skipped while dynamic
    // resolution scales the scene or a view mode is on. Quality Medium and Low switch it off. Takes effect from the next frame
    void setScreenSpaceReflections(bool enabled, f32 intensity = 1.0f, f32 maxDistance = 20.0f, f32 maxRoughness = 0.6f);
    bool screenSpaceReflectionsSupported() const; // same condition as softParticlesSupported()

    // Screen space traced global illumination (default off, shaders/Ssgi.hlsl): one bounce of indirect diffuse light per pixel, traced against the depth buffer. This is NOT
    // hardware ray tracing: only surfaces on screen can bounce light; a ray that leaves the screen or finds nothing takes the ambient light the surface had anyway (the probe
    // volume of setProbeGi where set, else the sky). The opaque meshes are drawn three more times (normal, albedo, ambient), then raysPerPixel (1-4) marches of 20 steps up to
    // radius meters, a temporal accumulation and three edge aware blurs, all fullscreen at full resolution. intensity 0..4. Skinned meshes get it too (not the ones with a surface shader). With Toon or
    // Unlit lighting it does nothing. Surface shaders' own albedo is not seen (the material's is used). Moving lights and objects trail by about ten frames; particles and
    // transparent surfaces in front of an opaque one get its light too. Main view only; skipped while dynamic resolution scales the scene or a view mode is on. Quality
    // Medium and Low switch it off. Not on WebGPU. Takes effect from the next frame
    void setScreenSpaceGi(bool enabled, f32 intensity = 1.0f, f32 radius = 4.0f, u32 raysPerPixel = 2);
    bool screenSpaceGiSupported() const;

    // Shadow cache (default off): the shadow passes skip an atlas (the sun cascades, the local light tiles) when a hash of everything they would draw is the same as the frame
    // that filled it: every instance and bone palette of the draw list, the material table, the wind (only when a wind material exists) and the atlas's light space matrices.
    // The result is the same picture as without it. It helps a still camera or still scene (the sun atlas) and local lights with a moving camera (the tiles don't follow the
    // camera); a moving caster or camera anywhere redraws the atlas (the hash covers the whole list, not only what is inside the light's frustum). Costs one pass over the
    // instance memory per frame (about 0.1 ms per 10000 instances). A mesh replaced in place under the same id isn't noticed until something else changes
    void setShadowCache(bool enabled);
    u32 shadowCacheHits() const; // atlas draws skipped since the renderer was made
    // Opt-in (off by default, no cost when off): virtual sun shadows. The sun's map is a clipmap of levels cut into 512² pages in a grid fixed in light space; a page
    // is made only where the view's frustum (up to ShadowSettings::distance) has something to receive a shadow, and is kept until what is inside it changes: a still
    // scene draws no pages, a moving camera draws the newly seen ones, a moving caster the pages it touches and left. The sun turning, any material change (and, with
    // wind or vertex shader materials, every frame) or the camera moving 50 m along the light redraws all. Pages come from the CPU's view of the frustum and the
    // instances' bounding spheres, not from the visible pixels. The cascades are still drawn and are used where there is no page (volumetric fog and lit
    // particles read only them), so this costs more than cascades alone when pages change; lower ShadowSettings::size to pay for it. With sunSoftness the
    // edges are sharp at the contact and widen with the distance to the blocker: up to 12 texels from the pages, wider ones from the cascades (smoothFilter and
    // cascadeBlend don't apply to the pages). Off while ShadowSettings::enabled is off, at quality level 0 and on WebGPU
    void setVirtualShadows(const VirtualShadowSettings& settings);
    VirtualShadowStats virtualShadowStats() const;
    // Opt-in (off by default, no cost when off): depth of field (shaders/Dof.hlsl). Two fullscreen draws at the end of the main view's scene (a circle of confusion from the
    // depth, then a 16 tap disc gather), before bloom, so highlights bloom after being blurred. focusDistance (meters) is sharp; blur grows behind it up to maxBlurPx pixels
    // (at infinity) and in front of it up to the same; sharpZone (0..0.9) widens the sharp zone as a fraction of maxBlurPx. Pixels with no blur around cost two reads.
    // Skipped while dynamic resolution scales the scene or a view mode is on. Needs the scene depth (depthOfFieldSupported()). About +0.5 ms at 720p with much blur. Takes
    // effect from the next frame
    void setDepthOfField(bool enabled, f32 focusDistance = 6.0f, f32 maxBlurPx = 6.0f, f32 sharpZone = 0.15f);
    bool depthOfFieldSupported() const; // same condition as softParticlesSupported()
    // Opt-in (off by default, no cost when off): temporal anti-aliasing (shaders/Taa.hlsl). The main view's projection is jittered by a sub-pixel Halton offset every
    // frame, and at the end of the scene two fullscreen draws (a velocity pass from the depth, a resolve against a ping-pong history with a 3x3 color clamp) blend the
    // frames. Much steadier edges, thin lines and specular shimmer than FXAA (which stays on in the uber pass: it is cheap and softens what is left). Needs the scene
    // depth (taaSupported()); skipped while dynamic resolution scales the scene or a view mode is on. feedback (0..0.98) is the weight of the history: higher is smoother
    // and ghosts more. The velocity covers camera motion only, so objects moving on their own trail slightly. About +0.3 ms at 720p. Takes effect from the next frame
    void setTaa(bool enabled, f32 feedback = 0.9f);
    bool taaSupported() const; // same condition as softParticlesSupported()
    bool autoExposureSupported() const; // PostParams::autoExposure: needs compute. Not on WebGPU
    // Opt-in (off by default, no cost when off): screen-space ambient occlusion (shaders/Ssao.hlsl). Keeps the scene pass's depth, then four fullscreen draws
    // (half resolution occlusion, two blurs, one multiply into the HDR scene) darken creases and contact points. radius is in world units, strength scales the
    // darkening (1 = default), samples (4-16) trades noise for GPU time: about 0.06 ms per sample at 720p on integrated graphics. Main view only (offscreen targets get none). Takes effect from the next frame's scene pass. Its GPU time counts in the opaque pass
    // gtao = true swaps the hemisphere estimator for ground truth AO (horizon based, two slices per pixel, taps / 4 steps per side): cleaner flat surfaces and creases
    // for about the same cost, but its darkening is not tuned like the old look (strength 1 is a good start)
    void setAmbientOcclusion(bool enabled, f32 radius = 0.6f, f32 strength = 1.0f, u32 samples = 8, bool gtao = false);
    bool ambientOcclusionSupported() const; // same condition as softParticlesSupported()
    // Opt-in (off by default, no cost when off): sun light shafts (shaders/Shafts.hlsl). Keeps the scene pass's depth, then two fullscreen draws (a 24 step march toward
    // the sun at quarter resolution, one additive composite) put glow into the sky around objects in front of the sun, tinted by FrameParams::sunColor. intensity scales
    // the glow, length is how much of the way to the sun the march covers (0..1). Main view only; none when the sun is behind the camera, fading as it leaves the screen.
    // Takes effect from the next frame's scene pass. Its GPU time counts in the opaque pass
    void setLightShafts(bool enabled, f32 intensity = 0.5f, f32 length = 0.8f);
    bool lightShaftsSupported() const; // same condition as softParticlesSupported()
    // Opt-in (off by default, no cost when off): edge-detect outline (shaders/Outline.hlsl). Keeps the scene pass's depth, then one fullscreen draw inks the nearer pixel of every
    // depth edge: silhouettes and the creases of convex corners (inner lines the hull outline of material features doesn't give), never flat surfaces. widthPx is the pixel
    // distance of the samples (1..4), threshold the bend of the depth profile that starts a line (about 0.5 catches most creases, higher keeps only silhouettes and sharp
    // folds), color the linear ink color, opacity 0..1. Main view only; drawn after opaque 3D, so particles, sprites and decals are not outlined. Takes effect from the next
    // frame's scene pass. Its GPU time counts in the opaque pass
    void setEdgeOutline(bool enabled, f32 widthPx = 1.0f, f32 threshold = 0.5f, Vec3 color = {0.02f, 0.02f, 0.03f}, f32 opacity = 1.0f);
    bool edgeOutlineSupported() const; // same condition as softParticlesSupported()
    // Opt-in (off by default, no cost when off): screen space contact shadows (shaders/ContactShadows.hlsl). Keeps the scene pass's depth, then one fullscreen draw walks a short
    // ray toward the sun from every sun facing pixel (steps 2..32 samples over length meters) and darkens it where the depth buffer shows something just in front of the ray
    // (thickness meters deep at most): small sharp shadows the cascaded shadow maps are too coarse for (feet, props, cracks). strength 0..1 is how dark. It darkens the whole
    // pixel (ambient too), like ambient occlusion, so keep strength modest. Main view only; takes effect from the next frame's scene pass. Its GPU time counts in the opaque pass
    void setContactShadows(bool enabled, f32 length = 0.6f, f32 strength = 0.7f, u32 steps = 12, f32 thickness = 0.4f);
    bool contactShadowsSupported() const; // same condition as softParticlesSupported()
    // Opt-in (off by default; off costs a branch in the light loop): Forward+ (docs/DECISIONS.md 2026-12-17, notes/archive/FORWARD_PLUS_DESIGN_2026-12-17.md).
    // A compute pass before the scene pass lists the point lights that touch each cluster of the view (screen tiles × exponential depth slices) and
    // the pixel shader lights from its cluster's list instead of the 8 per-object picks, so a frame can have up to kMaxForwardPlusLights lights.
    // Main view only, perspective cameras only (others keep the picks). Takes effect from the next frame
    void setForwardPlus(const ForwardPlusSettings& settings);
    const ForwardPlusSettings& forwardPlus() const;
    bool forwardPlusSupported() const; // false where the light culling pipeline can't be made (no compute): setForwardPlus then does nothing. True on DX12, Vulkan and WebGPU
    bool forwardPlusActive() const;    // the last frame was lit through the clusters (on, supported, a perspective view and at least one light)
    // Point lights of the last main view: submitted by the caller, used (after the limit: kMaxPointLights, or maxLights when lit through the clusters)
    struct LightStats {
        u32 submitted = 0, used = 0;
    };
    LightStats lightStats() const;
    // Sun shadows (project setting). When size/cascade count change, a new shadow map is made (the old one remains)
    void setShadows(const ShadowSettings& shadows);
    const ShadowSettings& shadows() const;
    // Shadow pass: DrawList::submit calls it before the main view 3D (once per frame; does nothing if shadows are off).
    // All instances before frustum culling cast shadows (filtered per cascade by the light-space box)
    void drawShadows(const DrawList& list);
    // Planar reflection (FrameParams::planarReflection), called by DrawList::submit after the shadows: true when the mirrored pass is now open
    // (draw the solid part of the list, then endReflection)
    bool beginReflection(const DrawList& list);
    void endReflection();

    // If false, this frame isn't drawn (minimized etc.).
    // Waits until beginFrame can start right away. Called at the top of the frame, before input is read, it shortens the time from a key press to the screen
    // by the time beginFrame would have waited. Optional
    void waitForFrame();
    bool beginFrame(const FrameParams& params);
    // Split screen: finishes the view drawn so far and starts another one in the same frame, in its own FrameParams::viewport (views must not overlap;
    // what no view covers is black). Then submit that view's DrawList; the first view's list has to live until the frame ends. UI and other overlays come once,
    // after the last view. Every view has its own shadows, reflections, TAA history and screen effects, so it costs about as much as its own frame
    // of that size; GpuTimes of the passes are the first view's. False (go on with the overlay) after kMaxViews and while a photo is taken.
    // Keep the order of the views from frame to frame
    bool nextView(const FrameParams& params);
    // Draws instances of the same mesh in one draw call (and one more per see-through material).
    void drawInstances(MeshId mesh, const InstanceData* instances, u32 count, MeshPart part = MeshPart::All);
    // One skinned mesh (one draw call per character): bones is the palette (joint count, max kMaxSkinJoints: a vertex names its joints with 8 bits)
    // prevBones: see DrawList::addSkinned. offsets: vertices moved in the bind pose (packVertexOffsets), uploaded once per frame however many passes draw them
    void drawSkinned(MeshId mesh, const InstanceData& instance, const BoneMatrix* bones, u32 boneCount, const BoneMatrix* prevBones = nullptr,
                     const PackedOffsets* offsets = nullptr, MeshPart part = MeshPart::All);
    bool meshSkinned(MeshId mesh) const;
    // Particles (DrawList::submit calls it after opaque 3D): one draw call, GPU pass Vfx
    void drawParticles(const Particle* particles, u32 count);
    // ParticleLook in the order given, a draw call per run of the same blending (multiply or not) and shader. shaders: createParticleShader ids, one per
    // particle, null = all built in
    void drawParticleLooks(const ParticleLook* looks, const u16* shaders, u32 count);
    // Sprites in draw order (DrawList::submit sorts them and calls this after opaque 3D, before particles): one draw call, GPU pass Vfx
    void drawSprites(const Sprite* sprites, u32 count);
    // Decals in draw order (DrawList::submit calls it after opaque 3D, before sprites): one draw call, GPU pass Vfx. Needs setDecals(true) from an earlier frame
    void drawDecals(const Decal* decals, u32 count);
    // Distortions for this frame's main view (DrawList::submit calls it): kept until the post pass, only the first kMaxDistortionsPerFrame count
    void drawDistortions(const Distortion* distortions, u32 count);
    // Ambient occlusion (DrawList::submit calls it after opaque 3D, before decals). Needs setAmbientOcclusion(true) from an earlier frame
    void drawAmbientOcclusion();
    // Light shafts (DrawList::submit calls it after ambient occlusion, before decals). Needs setLightShafts(true) from an earlier frame
    void drawLightShafts();
    void drawVolumetricFog(); // no-op while off (called by DrawList::submit after the light shafts)
    // Contact shadows (DrawList::submit calls it after ambient occlusion). Needs setContactShadows(true) from an earlier frame
    void drawContactShadows();
    // Edge outline (DrawList::submit calls it after light shafts, before decals). Needs setEdgeOutline(true) from an earlier frame
    void drawEdgeOutline();
    // Color grading LUT (render::loadCubeLut): rgb sRGB values of kLutSize³ cells (red changes fastest). The index is PostParams::lut.
    // Not deleted: the user (ModelCache) reuses the index for the same file
    u32 createLut(const f32* rgb);
    void setPostOptions(const PostOptions& options); // player settings (rebuilds LUTs when color blindness correction changes)
    const PostOptions& postOptions() const;
    // Dynamic resolution: project-side values (dynamic/minScale/budgetMs/sharpness) and the player render scale are set separately
    void setDynamicResolution(bool dynamic, f32 minScale, f32 budgetMs, f32 sharpness);
    void setRenderScale(f32 maxScale); // 0.5..1
    void setUpscaler(Upscaler upscaler);
    // Opt-in (0 = off): reflection probes fade into each other and into the sky over this many meters inside their boxes, per pixel, instead of one probe per object.
    // Costs a box test per probe and pixel, and a cube read per probe the pixel is in
    void setProbeBlend(f32 distance);
    const ResolutionSettings& resolution() const;
    // Offscreen rendering (editor lookdev window, reflection probe baking): makes an 8-bit sRGB target paired with an HDR scene target of the same size.
    // Made once with a fixed size and reused (not deleted)
    mkrhi::RenderTarget createRenderTarget(u32 width, u32 height);
    mkrhi::Texture renderTargetTexture(mkrhi::RenderTarget target) const; // ImGui::Image (mkrhi::imguiTextureId)
    // After the main view 3D (DrawList::submit), before UI: draws list over the whole target with params' camera/lights/post and the lighting model.
    // The main view goes through post to the back buffer here, so no main view 3D is drawn after this (beginOverlay rebinds for UI)
    void drawToTarget(mkrhi::RenderTarget target, const FrameParams& params, const DrawList& list, LightingModel lighting);
    // Binds the back buffer to draw UI after 3D (the main view 3D goes through post to the back buffer here)
    void beginOverlay();
    // How many pages of kUiAtlasSize² either UI atlas may have (1 on WebGPU). A page takes memory from its first updateUiAtlas on
    u32 uiAtlasPages() const;
    // Changes one region of a UI atlas (anytime; uploaded to the GPU before the next drawUi). pixels are w×h with no gaps between rows.
    // Page p starts at x = p * kUiAtlasSize; a region lies in one page
    void updateUiAtlas(UiAtlas atlas, u32 x, u32 y, u32 w, u32 h, const u8* pixels);
    // Draws 2D UI: after 3D, at native back buffer resolution (independent of dynamic resolution), no depth. One draw call,
    // and one more at each change of the blend (kUiBlendMask). Blurs (kUiBackdrop, kUiLayer) cost some passes over their box each, and
    // targets of the window's size from the first one on
    void drawUi(const UiQuad* quads, u32 count);
    void endFrame();
    void waitIdle();

    mkrhi::Device& device(); // debug UI drawing (mkrhi::imgui*)
    // The host's parallel-for from RendererDesc (serial if none): DrawList culling
    void parallelFor(u32 count, u32 minChunk, const std::function<void(u32 begin, u32 end)>& body) const;
    u32 width() const;
    u32 height() const;

    // HDR output: from the next frame on. The window follows the system's HDR switch and the display it is on (checked once a second)
    void setHdrOutput(const HdrOutput& output);
    const HdrOutput& hdrOutput() const;
    bool hdrAvailable() const; // the display under the window takes HDR now (never in a browser)
    bool hdrActive() const;    // the window is drawn in HDR
    f32 displayPeak() const;   // what the display says it can show, nits (0 = unknown)

    void setVsync(bool enabled);
    bool vsync() const;
    // Reads the back buffer at the next endFrame and passes it to fn (the host saves it). Deferred a frame if captureTarget is pending
    void requestCapture(CaptureFn fn, void* user);
    // The same, but in HDR output the values the display gets (PQ codes, 8-bit; empty unless HdrOutput::simulate). requestCapture always gives the ordinary picture:
    // for it, one frame is drawn without the highlights
    void requestDisplayCapture(CaptureFn fn, void* user);
    // Photo: the next frame draws its main view at scale (1-4) times the window's size, with every effect it has on screen, and passes the picture to fn at
    // endFrame, without the UI and debug drawing over it. The window shows the same frame as always. The targets are made for that one frame and it waits for
    // the GPU: a hitch, and memory for the size (the scale is lowered to stay under kMaxPhotoSide a side). One capture per frame: requestCapture waits for the next
    void requestPhoto(u32 scale, CaptureFn fn, void* user);
    bool photoPending() const;
    // At this frame's endFrame, reads the offscreen target (drawn with drawToTarget) into out (sRGB 8-bit, waits for the GPU).
    // Reflection probe baking. out must live until endFrame. requestCapture in the same frame is deferred to the next frame
    void captureTarget(mkrhi::RenderTarget target, Image* out);

    // Pixel inspector: at this frame's endFrame, reads one pixel and fills pixelInspect() (waits for the GPU, so ask only while the user
    // is picking). target none = the main view and (x, y) is a back buffer pixel; else an offscreen target drawn with drawToTarget this
    // frame and (x, y) is a pixel of its image. A frame with captureTarget/requestCapture reads nothing (valid stays false)
    void inspectPixel(u32 x, u32 y, mkrhi::RenderTarget target = {});
    const PixelInspect& pixelInspect() const;

    const char* adapterName() const;
    const GpuInfo& gpu() const;
    const char* initError() const; // reason when init() returns false
    bool isUma() const;
    const RenderStats& stats() const;
    bool supportsDebugView(DebugView view) const; // whether this build/device can draw that view mode
    mkrhi::GpuMemory gpuMemory() const; // a driver query, so not called every frame (FrameStats does it every report period)

private:
    void beginView(const FrameParams& params);
    struct Impl;
    Impl* m = nullptr;
};

} // namespace mkrender
