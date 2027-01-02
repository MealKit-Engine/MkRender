#include "ProjectLook.h"

#include <cmath>
#include <cstdlib>
#include <map>
#include <sstream>

namespace mkrender::tool {
namespace {

void readValue(const std::string& text, std::string& out) { out = text; }
void readValue(const std::string& text, bool& out) {
    if (text == "true" || text == "false") out = text == "true";
}
void readValue(const std::string& text, f32& out) {
    char* end = nullptr;
    const f32 v = std::strtof(text.c_str(), &end);
    if (end != text.c_str() && std::isfinite(v)) out = v;
}
void readValue(const std::string& text, u32& out) {
    char* end = nullptr;
    const unsigned long v = std::strtoul(text.c_str(), &end, 10);
    if (end != text.c_str() && text[0] != '-') out = static_cast<u32>(v);
}

} // namespace

ProjectLook parseProjectLook(const std::string& projectText) {
    std::map<std::string, std::string> lines;
    std::istringstream in(projectText);
    for (std::string line; std::getline(in, line);) {
        while (!line.empty() && (line.back() == '\r' || line.back() == ' ')) line.pop_back();
        const size_t space = line.find(' ');
        if (space != std::string::npos && line[0] != '#') lines[line.substr(0, space)] = line.substr(space + 1);
    }
    ProjectLook look;
    const auto read = [&](const char* key, auto& value) {
        if (const auto it = lines.find(key); it != lines.end() && !it->second.empty()) readValue(it->second, value);
    };
    read("lightingModel", look.lightingModel);
    read("toonRamp", look.toonRamp);
    read("pointLightsPerObject", look.pointLightsPerObject);
    read("shadows", look.shadows);
    read("shadowCascades", look.shadowCascades);
    read("shadowMapSize", look.shadowMapSize);
    read("shadowDistance", look.shadowDistance);
    read("shadowLocalSlots", look.shadowLocalSlots);
    read("shadowLocalSize", look.shadowLocalSize);
    read("shadowSunSoftness", look.shadowSunSoftness);
    read("shadowCascadeBlend", look.shadowCascadeBlend);
    read("shadowSplitLambda", look.shadowSplitLambda);
    read("shadowSmoothFilter", look.shadowSmoothFilter);
    read("physicalShading", look.physicalShading);
    read("autoExposure", look.autoExposure);
    read("autoExposureMin", look.autoExposureMin);
    read("autoExposureMax", look.autoExposureMax);
    read("autoExposureSpeedBright", look.autoExposureSpeedBright);
    read("autoExposureSpeedDark", look.autoExposureSpeedDark);
    read("proceduralSky", look.proceduralSky);
    read("proceduralSkyIntensity", look.proceduralSkyIntensity);
    read("proceduralSkyHaze", look.proceduralSkyHaze);
    read("proceduralSkySunSize", look.proceduralSkySunSize);
    read("proceduralSkyFog", look.proceduralSkyFog);
    read("upscaler", look.upscaler);
    read("upscaleSharpness", look.upscaleSharpness);
    read("probeBlendDistance", look.probeBlendDistance);
    read("shadowCache", look.shadowCache);
    read("forwardPlus", look.forwardPlus);
    read("forwardPlusAutoLights", look.forwardPlusAutoLights);
    read("forwardPlusMaxLights", look.forwardPlusMaxLights);
    read("forwardPlusMaxPerCluster", look.forwardPlusMaxPerCluster);
    read("ambientOcclusion", look.ambientOcclusion);
    read("ambientOcclusionGtao", look.ambientOcclusionGtao);
    read("ambientOcclusionRadius", look.ambientOcclusionRadius);
    read("ambientOcclusionStrength", look.ambientOcclusionStrength);
    read("ambientOcclusionSamples", look.ambientOcclusionSamples);
    read("probeGi", look.probeGi);
    read("probeGiCenterX", look.probeGiCenterX);
    read("probeGiCenterY", look.probeGiCenterY);
    read("probeGiCenterZ", look.probeGiCenterZ);
    read("probeGiHalfX", look.probeGiHalfX);
    read("probeGiHalfY", look.probeGiHalfY);
    read("probeGiHalfZ", look.probeGiHalfZ);
    read("probeGiPerFrame", look.probeGiPerFrame);
    read("probeGiIntensity", look.probeGiIntensity);
    read("dynamicGi", look.dynamicGi);
    read("dynamicGiDistance", look.dynamicGiDistance);
    read("dynamicGiIntensity", look.dynamicGiIntensity);
    read("volumetricFog", look.volumetricFog);
    read("volumetricFogDensity", look.volumetricFogDensity);
    read("volumetricFogDistance", look.volumetricFogDistance);
    read("volumetricFogHeightFalloff", look.volumetricFogHeightFalloff);
    read("screenSpaceReflections", look.screenSpaceReflections);
    read("screenSpaceReflectionsIntensity", look.screenSpaceReflectionsIntensity);
    read("screenSpaceReflectionsDistance", look.screenSpaceReflectionsDistance);
    read("screenSpaceGi", look.screenSpaceGi);
    read("screenSpaceGiIntensity", look.screenSpaceGiIntensity);
    read("screenSpaceGiRadius", look.screenSpaceGiRadius);
    read("screenSpaceGiRays", look.screenSpaceGiRays);
    read("virtualShadows", look.virtualShadows);
    read("virtualShadowTexel", look.virtualShadowTexel);
    read("virtualShadowLevels", look.virtualShadowLevels);
    read("virtualShadowPages", look.virtualShadowPages);
    read("gpuCulling", look.gpuCulling);
    read("gpuOcclusionCulling", look.gpuOcclusionCulling);
    read("motionBlur", look.motionBlur);
    read("motionBlurShutter", look.motionBlurShutter);
    read("depthOfField", look.depthOfField);
    read("depthOfFieldFocus", look.depthOfFieldFocus);
    read("depthOfFieldBlur", look.depthOfFieldBlur);
    read("taa", look.taa);
    read("taaFeedback", look.taaFeedback);
    read("lightShafts", look.lightShafts);
    read("lightShaftsIntensity", look.lightShaftsIntensity);
    read("lightShaftsLength", look.lightShaftsLength);
    read("edgeOutline", look.edgeOutline);
    read("edgeOutlineWidth", look.edgeOutlineWidth);
    read("edgeOutlineThreshold", look.edgeOutlineThreshold);
    read("edgeOutlineOpacity", look.edgeOutlineOpacity);
    read("contactShadows", look.contactShadows);
    read("contactShadowsLength", look.contactShadowsLength);
    read("contactShadowsStrength", look.contactShadowsStrength);
    read("contactShadowsSteps", look.contactShadowsSteps);
    read("hatching", look.hatching);
    read("hatchingSpacing", look.hatchingSpacing);
    read("hatchingStrength", look.hatchingStrength);
    read("hatchingThreshold", look.hatchingThreshold);
    read("cullCharactersSize", look.cullCharactersSize);
    read("cullPropsSize", look.cullPropsSize);
    read("cullEnvironmentSize", look.cullEnvironmentSize);
    return look;
}

std::string setProjectValue(const std::string& projectText, const std::string& key, const std::string& value) {
    const std::string end = projectText.find("\r\n") != std::string::npos ? "\r\n" : "\n";
    std::string out;
    bool found = false;
    for (size_t at = 0; at < projectText.size();) {
        const size_t newline = projectText.find('\n', at);
        const size_t next = newline == std::string::npos ? projectText.size() : newline + 1;
        std::string line = projectText.substr(at, next - at);
        if (line.rfind(key + " ", 0) == 0) { // every such line: the last one counts
            const size_t tail = line.find_last_not_of("\r\n");
            line = key + " " + value + line.substr(tail + 1);
            found = true;
        }
        out += line;
        at = next;
    }
    if (!found) {
        if (!out.empty() && out.back() != '\n') out += end;
        out += key + " " + value + end;
    }
    return out;
}

void applyProjectLook(const ProjectLook& s, Renderer& r, bool lens) {
    r.setTaa(s.taa, s.taaFeedback);
    r.setProbeGi(s.probeGi, {s.probeGiCenterX, s.probeGiCenterY, s.probeGiCenterZ}, {s.probeGiHalfX, s.probeGiHalfY, s.probeGiHalfZ},
                 s.probeGiPerFrame, s.probeGiIntensity);
    r.setDynamicGi(s.dynamicGi, s.dynamicGiDistance, s.dynamicGiIntensity);
    r.setVolumetricFog(s.volumetricFog, s.volumetricFogDensity, 0.5f, s.volumetricFogDistance, s.volumetricFogHeightFalloff);
    r.setShadowCache(s.shadowCache);
    r.setScreenSpaceReflections(s.screenSpaceReflections, s.screenSpaceReflectionsIntensity, s.screenSpaceReflectionsDistance);
    r.setScreenSpaceGi(s.screenSpaceGi, s.screenSpaceGiIntensity, s.screenSpaceGiRadius, s.screenSpaceGiRays);
    r.setVirtualShadows({s.virtualShadows, s.virtualShadowTexel, s.virtualShadowLevels, s.virtualShadowPages});
    r.setGpuCulling(s.gpuCulling, s.gpuOcclusionCulling);
    r.setMotionBlur(lens && s.motionBlur, s.motionBlurShutter);
    r.setDepthOfField(lens && s.depthOfField, s.depthOfFieldFocus, s.depthOfFieldBlur);
    r.setLightsPerObject(s.pointLightsPerObject);
    ShadowSettings shadows;
    shadows.enabled = s.shadows;
    shadows.cascades = s.shadowCascades;
    shadows.size = s.shadowMapSize;
    shadows.distance = s.shadowDistance;
    shadows.localSlots = s.shadowLocalSlots;
    shadows.localSize = s.shadowLocalSize;
    shadows.sunSoftness = s.shadowSunSoftness;
    shadows.cascadeBlend = s.shadowCascadeBlend;
    shadows.splitLambda = s.shadowSplitLambda;
    shadows.smoothFilter = s.shadowSmoothFilter;
    r.setShadows(shadows);
    r.setPhysicalShading(s.physicalShading);
    r.setUpscaler(s.upscaler == "Edge" ? Upscaler::Edge : s.upscaler == "Temporal" ? Upscaler::Temporal : Upscaler::Bilinear);
    r.setDynamicResolution(false, 0.5f, 8.0f, s.upscaleSharpness); // the view's scale is fixed; only the sharpening is taken
    r.setProbeBlend(s.probeBlendDistance);
    r.setAmbientOcclusion(s.ambientOcclusion, s.ambientOcclusionRadius, s.ambientOcclusionStrength, s.ambientOcclusionSamples, s.ambientOcclusionGtao);
    r.setLightShafts(s.lightShafts, s.lightShaftsIntensity, s.lightShaftsLength);
    r.setContactShadows(s.contactShadows, s.contactShadowsLength, s.contactShadowsStrength, s.contactShadowsSteps);
    r.setHatching(s.hatching, s.hatchingSpacing, s.hatchingStrength, s.hatchingThreshold);
    r.setEdgeOutline(s.edgeOutline, s.edgeOutlineWidth, s.edgeOutlineThreshold, {0.02f, 0.02f, 0.03f}, s.edgeOutlineOpacity);
    ForwardPlusSettings forwardPlus;
    const bool supported = r.forwardPlusSupported();
    forwardPlus.enabled = supported && s.forwardPlus == "On";
    forwardPlus.automatic = supported && s.forwardPlus == "Auto";
    forwardPlus.autoLights = s.forwardPlusAutoLights;
    forwardPlus.maxLights = s.forwardPlusMaxLights;
    forwardPlus.maxPerCluster = s.forwardPlusMaxPerCluster;
    r.setForwardPlus(forwardPlus);
}

void applyProjectViewStyle(const ProjectLook& s, FrameParams& frame) {
    frame.proceduralSky.enabled = s.proceduralSky;
    frame.proceduralSky.intensity = s.proceduralSkyIntensity;
    frame.proceduralSky.haze = s.proceduralSkyHaze;
    frame.proceduralSky.sunDiskSize = s.proceduralSkySunSize;
    frame.proceduralSky.fog = s.proceduralSkyFog;
    frame.post.autoExposure = s.autoExposure;
    frame.post.autoExposureMin = s.autoExposureMin;
    frame.post.autoExposureMax = s.autoExposureMax;
    frame.post.autoExposureSpeedBright = s.autoExposureSpeedBright;
    frame.post.autoExposureSpeedDark = s.autoExposureSpeedDark;
}

} // namespace mkrender::tool
