export module vge:scene_io;

import std;
import :math;
import :pbr;

export namespace vge {

struct SerializedProp {
    std::string name;
    std::string kind = "crate"; // "crate", "sphere", "light"
    Vec3 position{};
    Vec3 rotationDeg{};
    Vec3 scale{1.0f, 1.0f, 1.0f};
    Vec3 color{0.85f, 0.72f, 0.50f};
    float metallic = 0.1f;
    float roughness = 0.55f;
    float lightIntensity = 12.0f;
    float lightRange = 12.0f;
    bool dynamicPhysics = false;
};

struct SerializedTrigger {
    std::string name;
    Vec3 center{};
    Vec3 halfExtents{3.0f, 2.5f, 3.0f};
};

struct SceneSnapshot {
    std::string worldKind = "stormwind_demo"; // "stormwind_demo", "studio", "file"
    std::string worldPath;
    std::string characterPath;
    Vec3 playerPosition{0.0f, 0.0f, 8.0f};
    float playerYawDeg = 180.0f;
    float modelYawOffsetDeg = 0.0f;
    PbrRenderSettings renderSettings{};
    std::vector<SerializedProp> props;
    std::vector<SerializedTrigger> triggers;
};

void saveSceneSnapshot(const std::filesystem::path& path, const SceneSnapshot& snapshot);
SceneSnapshot loadSceneSnapshot(const std::filesystem::path& path);

// Unreal-style standalone engine graphics preset JSON save/load
void saveGraphicsConfig(const std::filesystem::path& path, const PbrRenderSettings& settings);
PbrRenderSettings loadGraphicsConfig(const std::filesystem::path& path);

} // namespace vge
