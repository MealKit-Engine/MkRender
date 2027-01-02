#pragma once

#include "mkrender/Renderer.h"

#include <string>

// The look settings of a mealkit.project (shadows, ambient occlusion, reflections, fog ...), put on the renderer the way the engine's
// game::applyRenderStyle does, so the view shows what the game shows. Names and defaults are those of game::ProjectSettings: a setting that isn't
// in the file has the engine's default. Not taken over: dynamic resolution (the editor always draws at full size) and the player's own options.
namespace mkrender::tool {

struct ProjectLook {
    std::string lightingModel = "Pbr", toonRamp;
    u32 pointLightsPerObject = 4;
    bool shadows = true;
    u32 shadowCascades = 2, shadowMapSize = 1024;
    f32 shadowDistance = 40.0f;
    u32 shadowLocalSlots = 0, shadowLocalSize = 512;
    f32 shadowSunSoftness = 0.0f;
    f32 shadowCascadeBlend = 0.0f, shadowSplitLambda = 0.8f;
    bool shadowSmoothFilter = false;
    bool physicalShading = false;
    bool autoExposure = false;
    f32 autoExposureMin = -3.0f, autoExposureMax = 3.0f, autoExposureSpeedBright = 3.0f, autoExposureSpeedDark = 1.0f;
    bool proceduralSky = false;
    f32 proceduralSkyIntensity = 1.0f, proceduralSkyHaze = 1.0f, proceduralSkySunSize = 0.53f;
    bool proceduralSkyFog = true;
    // How a reduced 3D picture is brought back to full size (seen with the panel's preview render scale)
    std::string upscaler = "Bilinear";
    f32 upscaleSharpness = 0.5f;
    f32 probeBlendDistance = 0.0f;
    bool shadowCache = false;
    std::string forwardPlus = "Auto";
    u32 forwardPlusAutoLights = 64, forwardPlusMaxLights = 4096, forwardPlusMaxPerCluster = 32;
    bool ambientOcclusion = false, ambientOcclusionGtao = false;
    f32 ambientOcclusionRadius = 0.6f, ambientOcclusionStrength = 1.0f;
    u32 ambientOcclusionSamples = 8;
    bool probeGi = false;
    f32 probeGiCenterX = 0.0f, probeGiCenterY = 2.0f, probeGiCenterZ = 0.0f, probeGiHalfX = 12.0f, probeGiHalfY = 3.0f, probeGiHalfZ = 12.0f;
    u32 probeGiPerFrame = 2;
    f32 probeGiIntensity = 1.0f;
    bool dynamicGi = false;
    f32 dynamicGiDistance = 48.0f, dynamicGiIntensity = 1.0f;
    bool volumetricFog = false;
    f32 volumetricFogDensity = 0.02f, volumetricFogDistance = 60.0f, volumetricFogHeightFalloff = 0.0f;
    bool screenSpaceReflections = false;
    f32 screenSpaceReflectionsIntensity = 1.0f, screenSpaceReflectionsDistance = 20.0f;
    bool screenSpaceGi = false;
    f32 screenSpaceGiIntensity = 1.0f, screenSpaceGiRadius = 4.0f;
    u32 screenSpaceGiRays = 2;
    bool virtualShadows = false;
    f32 virtualShadowTexel = 0.006f;
    u32 virtualShadowLevels = 4, virtualShadowPages = 64;
    bool gpuCulling = false, gpuOcclusionCulling = true;
    bool motionBlur = false;
    f32 motionBlurShutter = 0.5f;
    bool depthOfField = false;
    f32 depthOfFieldFocus = 8.0f, depthOfFieldBlur = 6.0f;
    bool taa = false;
    f32 taaFeedback = 0.9f;
    bool lightShafts = false;
    f32 lightShaftsIntensity = 0.5f, lightShaftsLength = 0.8f;
    bool edgeOutline = false;
    f32 edgeOutlineWidth = 1.0f, edgeOutlineThreshold = 0.5f, edgeOutlineOpacity = 1.0f;
    bool contactShadows = false;
    f32 contactShadowsLength = 0.6f, contactShadowsStrength = 0.7f;
    u32 contactShadowsSteps = 12;
    bool hatching = false;
    f32 hatchingSpacing = 4.0f, hatchingStrength = 0.7f, hatchingThreshold = 0.6f;
    // Models smaller on screen than this (bounding radius / distance) aren't drawn, by the folder under assets/models (ModelLod.h)
    f32 cullCharactersSize = 0.0f, cullPropsSize = 0.004f, cullEnvironmentSize = 0.0f;
};

// Reads "key value" lines; other keys are passed over, a value that can't be read leaves the default
ProjectLook parseProjectLook(const std::string& projectText);

// Everything but the lighting model and the toon ramp (the app has its own choice of the model). lens: depth of field and motion blur too:
// their focus is meant for the game's camera, so in an editor they are asked for separately
void applyProjectLook(const ProjectLook& look, Renderer& renderer, bool lens);

// The settings that live in each frame (procedural sky, automatic exposure), as game::applyViewStyle: call after the scene's environment and post values
void applyProjectViewStyle(const ProjectLook& look, FrameParams& frame);

// The project file's text with "key value" set: the key's line is replaced, or one is added at the end. Other lines stay as they are
std::string setProjectValue(const std::string& projectText, const std::string& key, const std::string& value);

} // namespace mkrender::tool
