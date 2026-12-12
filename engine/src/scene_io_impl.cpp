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
} // namespace

void saveSceneSnapshot(const std::filesystem::path& path, const SceneSnapshot& snap) {
    json root;
    root["version"] = 1;
    root["worldKind"] = snap.worldKind;
    root["worldPath"] = snap.worldPath;
    root["characterPath"] = snap.characterPath;
    root["playerPosition"] = toJson(snap.playerPosition);
    root["playerYawDeg"] = snap.playerYawDeg;
    root["modelYawOffsetDeg"] = snap.modelYawOffsetDeg;

    const auto& s = snap.renderSettings;
    root["renderSettings"] = {
        {"exposure", s.exposure},
        {"ambientStrength", s.ambientStrength},
        {"shadowRadius", s.shadowRadius},
        {"sunAzimuthDeg", s.sunAzimuthDeg},
        {"sunElevationDeg", s.sunElevationDeg},
        {"sunIntensity", s.sunIntensity},
        {"sunColor", toJson(s.sunColor)},
        {"skyColor", toJson(s.skyColor)},
        {"fogColor", toJson(s.fogColor)},
        {"fogDensity", s.fogDensity},
        {"enableShadows", s.enableShadows},
        {"enableFog", s.enableFog},
        {"enableFrustumCulling", s.enableFrustumCulling},
        {"enableToneMapping", s.enableToneMapping},
        {"enableVignette", s.enableVignette},
    };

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

    json trigArr = json::array();
    for (const auto& t : snap.triggers) {
        trigArr.push_back({
            {"name", t.name},
            {"center", toJson(t.center)},
            {"halfExtents", toJson(t.halfExtents)},
        });
    }
    root["triggers"] = std::move(trigArr);

    if (path.has_parent_path()) {
        std::filesystem::create_directories(path.parent_path());
    }
    std::ofstream out(path);
    if (!out) {
        throw std::runtime_error(std::format("Failed to write scene file: {}", path.string()));
    }
    out << root.dump(2) << '\n';
}

SceneSnapshot loadSceneSnapshot(const std::filesystem::path& path) {
    std::ifstream in(path);
    if (!in) {
        throw std::runtime_error(std::format("Failed to open scene file: {}", path.string()));
    }
    json root;
    in >> root;

    SceneSnapshot snap;
    snap.worldKind = root.value("worldKind", std::string("stormwind_demo"));
    snap.worldPath = root.value("worldPath", std::string{});
    snap.characterPath = root.value("characterPath", std::string{});
    if (root.contains("playerPosition")) snap.playerPosition = vec3FromJson(root["playerPosition"], snap.playerPosition);
    snap.playerYawDeg = root.value("playerYawDeg", 180.0f);
    snap.modelYawOffsetDeg = root.value("modelYawOffsetDeg", 0.0f);

    if (root.contains("renderSettings") && root["renderSettings"].is_object()) {
        const auto& rs = root["renderSettings"];
        auto& s = snap.renderSettings;
        s.exposure             = rs.value("exposure", s.exposure);
        s.ambientStrength      = rs.value("ambientStrength", s.ambientStrength);
        s.shadowRadius         = rs.value("shadowRadius", s.shadowRadius);
        s.sunAzimuthDeg        = rs.value("sunAzimuthDeg", s.sunAzimuthDeg);
        s.sunElevationDeg      = rs.value("sunElevationDeg", s.sunElevationDeg);
        s.sunIntensity         = rs.value("sunIntensity", s.sunIntensity);
        if (rs.contains("sunColor")) s.sunColor = vec3FromJson(rs["sunColor"], s.sunColor);
        if (rs.contains("skyColor")) s.skyColor = vec3FromJson(rs["skyColor"], s.skyColor);
        if (rs.contains("fogColor")) s.fogColor = vec3FromJson(rs["fogColor"], s.fogColor);
        s.fogDensity           = rs.value("fogDensity", s.fogDensity);
        s.enableShadows        = rs.value("enableShadows", s.enableShadows);
        s.enableFog            = rs.value("enableFog", s.enableFog);
        s.enableFrustumCulling = rs.value("enableFrustumCulling", s.enableFrustumCulling);
        s.enableToneMapping    = rs.value("enableToneMapping", s.enableToneMapping);
        s.enableVignette       = rs.value("enableVignette", s.enableVignette);
    }

    if (root.contains("props") && root["props"].is_array()) {
        for (const auto& jp : root["props"]) {
            SerializedProp p;
            p.name           = jp.value("name", std::string("Prop"));
            p.kind           = jp.value("kind", std::string("crate"));
            if (jp.contains("position"))    p.position    = vec3FromJson(jp["position"]);
            if (jp.contains("rotationDeg")) p.rotationDeg = vec3FromJson(jp["rotationDeg"]);
            if (jp.contains("scale"))       p.scale       = vec3FromJson(jp["scale"], {1, 1, 1});
            if (jp.contains("color"))       p.color       = vec3FromJson(jp["color"], {1, 1, 1});
            p.metallic       = jp.value("metallic", 0.1f);
            p.roughness      = jp.value("roughness", 0.55f);
            p.lightIntensity = jp.value("lightIntensity", 12.0f);
            p.lightRange     = jp.value("lightRange", 12.0f);
            p.dynamicPhysics = jp.value("dynamicPhysics", false);
            snap.props.push_back(std::move(p));
        }
    }

    if (root.contains("triggers") && root["triggers"].is_array()) {
        for (const auto& jt : root["triggers"]) {
            SerializedTrigger t;
            t.name = jt.value("name", std::string("Zone"));
            if (jt.contains("center"))      t.center      = vec3FromJson(jt["center"]);
            if (jt.contains("halfExtents")) t.halfExtents = vec3FromJson(jt["halfExtents"], {3, 2.5f, 3});
            snap.triggers.push_back(std::move(t));
        }
    }

    return snap;
}

} // namespace vge
