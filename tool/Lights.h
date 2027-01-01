#pragma once

#include "SceneFile.h"

#include <mkrender/PostArea.h>
#include <mkrender/WaterSurface.h>

#include <functional>

// Light and mood of a scene as the engine reads it: point_light objects (spots included), post_area objects, and the sun, sky and fog of a time
// of day. No window, no GPU.
namespace mkrender::tool {

// A point_light object -> the renderer's light, the same as the engine's render::addSceneLights. cookie: a picture's texture index (0: none).
// false: it gives no light (no intensity or range)
bool lightOf(const Scene& scene, const Entity& e, PointLight& out, const std::function<u32(const std::string& image)>& cookie = {});
bool isSpot(const Entity& e); // spotAngle above 0 and no rectangle
bool isAreaLight(const Entity& e); // areaWidth and areaHeight above 0: a glowing rectangle

// A post_area object -> the renderer's area, the same as the engine's render::addPostAreas
PostArea postAreaOf(const Scene& scene, const Entity& e);

// A water object -> its drawn surface, the same as the engine's render::waterSheets. false: nothing to draw (its `surface` is off, no size)
bool waterSheetOf(const Scene& scene, const Entity& e, WaterSheet& out);

// A decal object -> the renderer's decal, the same as the engine's render::addSceneDecals. picture: a premultiplied picture's texture index (0: none).
// false: nothing to draw from eye (no picture, no opacity, no size, too far). order: its `order` field, lower ones are drawn first
bool decalOf(const Scene& scene, const Entity& e, Vec3 eye, Decal& out, int& order, const std::function<u32(const std::string& image)>& picture);

// Sun, sky, ground and fog at an hour (0..24, solar time) of an equinox day: the sun rises in the east at 6 and stands highest at 12. At night
// the light is the moon's, opposite the sun. latitude: degrees north; north: which way north is, degrees from +z towards +x.
// The values are ordinary scene lines: nothing else is stored, and a game that wants a moving sun changes them itself.
// colors false: only the direction. Fog density, sky picture and post values stay
void setTimeOfDay(Environment& env, f32 hour, f32 latitude, f32 north, bool colors);
// The light and colors anime-style (toon) models are painted for: the neutral curve instead of tone mapping, and a sun and sky that add up to
// about 1, so a lit surface shows its texture's own color; bloom only from light over white. The sun's direction, fog, sky picture and the other
// post values stay
void setAnimeLook(Environment& env);
Vec3 sunAt(f32 hour, f32 latitude, f32 north); // towards the sun, below the horizon at night

} // namespace mkrender::tool
