module;

#include <nlohmann/json.hpp>

module vge;

import std;
import :math;
import :pbr;
import :scene_io;

namespace vge {

namespace {
using json = nlohmann::json;

json toJson(const Vec3& v) { return json::array({v.x, v.y, v.z}); }

Vec3 vec3FromJson(const json& j, const Vec3& fallback = {}) {
    if (j.is_array() && j.size() >= 3) {
        return {j[0].get<float>(), j[1].get<float>(), j[2].get<float>()};
    }
    return fallback;
}

json renderSettingsToJson(const PbrRenderSettings& s) {
    return {
        {"enableShadows", s.enableShadows},
        {"shadowBias", s.shadowBias},
        {"shadowSoftness", s.shadowSoftness},
        {"shadowRadius", s.shadowRadius},
        {"sunAzimuthDeg", s.sunAzimuthDeg},
        {"sunElevationDeg", s.sunElevationDeg},
        {"sunIntensity", s.sunIntensity},
        {"sunColor", toJson(s.sunColor)},
        {"skyColor", toJson(s.skyColor)},
        {"skyZenithColor", toJson(s.skyZenithColor)},
        {"skyHorizonColor", toJson(s.skyHorizonColor)},
        {"cloudCoverage", s.cloudCoverage},
        {"ambientStrength", s.ambientStrength},
        {"iblStrength", s.iblStrength},
        {"enableSkyDome", s.enableSkyDome},
        {"skyboxPreset", s.skyboxPreset},
        {"enableSkyboxCubemap", s.enableSkyboxCubemap},
        {"skyboxRotationDeg", s.skyboxRotationDeg},
        {"skyboxExposure", s.skyboxExposure},
        {"giStrength", s.giStrength},
        {"skyVisibilityStrength", s.skyVisibilityStrength},
        {"multiBounceStrength", s.multiBounceStrength},
        {"enableSsgi", s.enableSsgi},
        {"ssgiIntensity", s.ssgiIntensity},
        {"ssgiRadius", s.ssgiRadius},
        {"enableDynamicTimeOfDay", s.enableDynamicTimeOfDay},
        {"timeOfDayHours", s.timeOfDayHours},
        {"timeOfDaySpeed", s.timeOfDaySpeed},
        {"enableFog", s.enableFog},
        {"fogColor", toJson(s.fogColor)},
        {"fogDensity", s.fogDensity},
        {"fogBaseHeight", s.fogBaseHeight},
        {"fogHeightFalloff", s.fogHeightFalloff},
        {"fogMieScatter", s.fogMieScatter},
        {"enableGodRays", s.enableGodRays},
        {"godRayWeight", s.godRayWeight},
        {"enableSsao", s.enableSsao},
        {"ssaoRadius", s.ssaoRadius},
        {"ssaoIntensity", s.ssaoIntensity},
        {"ssaoBias", s.ssaoBias},
        {"enableBloom", s.enableBloom},
        {"bloomThreshold", s.bloomThreshold},
        {"bloomKnee", s.bloomKnee},
        {"bloomIntensity", s.bloomIntensity},
        {"bloomRadius", s.bloomRadius},
        {"toneMapper", s.toneMapper},
        {"exposure", s.exposure},
        {"contrast", s.contrast},
        {"saturation", s.saturation},
        {"colorTempShift", s.colorTempShift},
        {"vignetteStrength", s.vignetteStrength},
        {"filmGrain", s.filmGrain},
        {"chromaticAberration", s.chromaticAberration},
        {"enableToneMapping", s.enableToneMapping},
        {"enableVignette", s.enableVignette},
        {"enableFxaa", s.enableFxaa},
        {"enableFrustumCulling", s.enableFrustumCulling},
    };
}

void renderSettingsFromJson(const json& rs, PbrRenderSettings& s) {
    s.enableShadows = rs.value("enableShadows", s.enableShadows);
    s.shadowBias = rs.value("shadowBias", s.shadowBias);
    s.shadowSoftness = rs.value("shadowSoftness", s.shadowSoftness);
    s.shadowRadius = rs.value("shadowRadius", s.shadowRadius);
    s.sunAzimuthDeg = rs.value("sunAzimuthDeg", s.sunAzimuthDeg);
    s.sunElevationDeg = rs.value("sunElevationDeg", s.sunElevationDeg);
    s.sunIntensity = rs.value("sunIntensity", s.sunIntensity);
    if (rs.contains("sunColor")) s.sunColor = vec3FromJson(rs["sunColor"], s.sunColor);
    if (rs.contains("skyColor")) s.skyColor = vec3FromJson(rs["skyColor"], s.skyColor);
    if (rs.contains("skyZenithColor")) s.skyZenithColor = vec3FromJson(rs["skyZenithColor"], s.skyZenithColor);
    if (rs.contains("skyHorizonColor")) s.skyHorizonColor = vec3FromJson(rs["skyHorizonColor"], s.skyHorizonColor);
    s.cloudCoverage = rs.value("cloudCoverage", s.cloudCoverage);
    s.ambientStrength = rs.value("ambientStrength", s.ambientStrength);
    s.iblStrength = rs.value("iblStrength", s.iblStrength);
    s.enableSkyDome = rs.value("enableSkyDome", s.enableSkyDome);
    s.skyboxPreset = rs.value("skyboxPreset", s.skyboxPreset);
    s.enableSkyboxCubemap = rs.value("enableSkyboxCubemap", s.enableSkyboxCubemap);
    s.skyboxRotationDeg = rs.value("skyboxRotationDeg", s.skyboxRotationDeg);
    s.skyboxExposure = rs.value("skyboxExposure", s.skyboxExposure);
    s.giStrength = rs.value("giStrength", s.giStrength);
    s.skyVisibilityStrength = rs.value("skyVisibilityStrength", s.skyVisibilityStrength);
    s.multiBounceStrength = rs.value("multiBounceStrength", s.multiBounceStrength);
    s.enableSsgi = rs.value("enableSsgi", s.enableSsgi);
    s.ssgiIntensity = rs.value("ssgiIntensity", s.ssgiIntensity);
    s.ssgiRadius = rs.value("ssgiRadius", s.ssgiRadius);
    s.enableDynamicTimeOfDay = rs.value("enableDynamicTimeOfDay", s.enableDynamicTimeOfDay);
    s.timeOfDayHours = rs.value("timeOfDayHours", s.timeOfDayHours);
    s.timeOfDaySpeed = rs.value("timeOfDaySpeed", s.timeOfDaySpeed);
    s.enableFog = rs.value("enableFog", s.enableFog);
    if (rs.contains("fogColor")) s.fogColor = vec3FromJson(rs["fogColor"], s.fogColor);
    s.fogDensity = rs.value("fogDensity", s.fogDensity);
    s.fogBaseHeight = rs.value("fogBaseHeight", s.fogBaseHeight);
    s.fogHeightFalloff = rs.value("fogHeightFalloff", s.fogHeightFalloff);
    s.fogMieScatter = rs.value("fogMieScatter", s.fogMieScatter);
    s.enableGodRays = rs.value("enableGodRays", s.enableGodRays);
    s.godRayWeight = rs.value("godRayWeight", s.godRayWeight);
    s.enableSsao = rs.value("enableSsao", s.enableSsao);
    s.ssaoRadius = rs.value("ssaoRadius", s.ssaoRadius);
    s.ssaoIntensity = rs.value("ssaoIntensity", s.ssaoIntensity);
    s.ssaoBias = rs.value("ssaoBias", s.ssaoBias);
    s.enableBloom = rs.value("enableBloom", s.enableBloom);
    s.bloomThreshold = rs.value("bloomThreshold", s.bloomThreshold);
    s.bloomKnee = rs.value("bloomKnee", s.bloomKnee);
    s.bloomIntensity = rs.value("bloomIntensity", s.bloomIntensity);
    s.bloomRadius = rs.value("bloomRadius", s.bloomRadius);
    s.toneMapper = rs.value("toneMapper", s.toneMapper);
    s.exposure = rs.value("exposure", s.exposure);
    s.contrast = rs.value("contrast", s.contrast);
    s.saturation = rs.value("saturation", s.saturation);
    s.colorTempShift = rs.value("colorTempShift", s.colorTempShift);
    s.vignetteStrength = rs.value("vignetteStrength", s.vignetteStrength);
    s.filmGrain = rs.value("filmGrain", s.filmGrain);
    s.chromaticAberration = rs.value("chromaticAberration", s.chromaticAberration);
    s.enableToneMapping = rs.value("enableToneMapping", s.enableToneMapping);
    s.enableVignette = rs.value("enableVignette", s.enableVignette);
    s.enableFxaa = rs.value("enableFxaa", s.enableFxaa);
    s.enableFrustumCulling = rs.value("enableFrustumCulling", s.enableFrustumCulling);
}

} // namespace

void saveSceneSnapshot(const std::filesystem::path& path, const SceneSnapshot& snap) {
    json root;
    root["version"] = 2;
    root["worldKind"] = snap.worldKind;
    root["worldPath"] = snap.worldPath;
    root["characterPath"] = snap.characterPath;
    root["playerPosition"] = toJson(snap.playerPosition);
    root["playerYawDeg"] = snap.playerYawDeg;
    root["modelYawOffsetDeg"] = snap.modelYawOffsetDeg;
    root["renderSettings"] = renderSettingsToJson(snap.renderSettings);

    json propsArr = json::array();
    for (const auto& p : snap.props) {
        propsArr.push_back({
            {"name", p.name},
            {"kind", p.kind},
            {"position", toJson(p.position)},
            {"rotationDeg", toJson(p.rotationDeg)},
            {"scale", toJson(p.scale)},
            {"color", toJson(p.color)},
            {"metallic", p.metallic},
            {"roughness", p.roughness},
            {"lightIntensity", p.lightIntensity},
            {"lightRange", p.lightRange},
            {"dynamicPhysics", p.dynamicPhysics},
        });
    }
    root["props"] = std::move(propsArr);

    json triggersArr = json::array();
    for (const auto& t : snap.triggers) {
        triggersArr.push_back({
            {"name", t.name},
            {"center", toJson(t.center)},
            {"halfExtents", toJson(t.halfExtents)},
        });
    }
    root["triggers"] = std::move(triggersArr);

    std::ofstream out(path);
    if (!out) {
        throw std::runtime_error(std::format("Failed to open scene file for writing: {}", path.string()));
    }
    out << root.dump(2);
}

SceneSnapshot loadSceneSnapshot(const std::filesystem::path& path) {
    std::ifstream in(path);
    if (!in) {
        throw std::runtime_error(std::format("Failed to open scene file for reading: {}", path.string()));
    }
    json root;
    in >> root;

    SceneSnapshot snap;
    snap.worldKind = root.value("worldKind", "blackwind_temple");
    snap.worldPath = root.value("worldPath", "");
    snap.characterPath = root.value("characterPath", "");
    if (root.contains("playerPosition")) snap.playerPosition = vec3FromJson(root["playerPosition"], snap.playerPosition);
    snap.playerYawDeg = root.value("playerYawDeg", 180.0f);
    snap.modelYawOffsetDeg = root.value("modelYawOffsetDeg", 0.0f);

    if (root.contains("renderSettings") && root["renderSettings"].is_object()) {
        renderSettingsFromJson(root["renderSettings"], snap.renderSettings);
    }

    if (root.contains("props") && root["props"].is_array()) {
        for (const auto& j : root["props"]) {
            SerializedProp p;
            p.name = j.value("name", "Prop");
            p.kind = j.value("kind", "crate");
            if (j.contains("position")) p.position = vec3FromJson(j["position"]);
            if (j.contains("rotationDeg")) p.rotationDeg = vec3FromJson(j["rotationDeg"]);
            if (j.contains("scale")) p.scale = vec3FromJson(j["scale"], {1.0f, 1.0f, 1.0f});
            if (j.contains("color")) p.color = vec3FromJson(j["color"], {0.85f, 0.72f, 0.50f});
            p.metallic = j.value("metallic", 0.1f);
            p.roughness = j.value("roughness", 0.55f);
            p.lightIntensity = j.value("lightIntensity", 12.0f);
            p.lightRange = j.value("lightRange", 12.0f);
            p.dynamicPhysics = j.value("dynamicPhysics", false);
            snap.props.push_back(std::move(p));
        }
    }

    if (root.contains("triggers") && root["triggers"].is_array()) {
        for (const auto& j : root["triggers"]) {
            SerializedTrigger t;
            t.name = j.value("name", "Zone");
            if (j.contains("center")) t.center = vec3FromJson(j["center"]);
            if (j.contains("halfExtents")) t.halfExtents = vec3FromJson(j["halfExtents"], {3.0f, 2.5f, 3.0f});
            snap.triggers.push_back(std::move(t));
        }
    }
    return snap;
}

void saveGraphicsConfig(const std::filesystem::path& path, const PbrRenderSettings& settings) {
    json root;
    root["version"] = 2;
    root["renderSettings"] = renderSettingsToJson(settings);
    std::ofstream out(path);
    if (!out) {
        throw std::runtime_error(std::format("Failed to open graphics config for writing: {}", path.string()));
    }
    out << root.dump(2);
}

PbrRenderSettings loadGraphicsConfig(const std::filesystem::path& path) {
    std::ifstream in(path);
    if (!in) {
        throw std::runtime_error(std::format("Failed to open graphics config for reading: {}", path.string()));
    }
    json root;
    in >> root;
    PbrRenderSettings settings;
    if (root.contains("renderSettings") && root["renderSettings"].is_object()) {
        renderSettingsFromJson(root["renderSettings"], settings);
    }
    return settings;
}

} // namespace vge
