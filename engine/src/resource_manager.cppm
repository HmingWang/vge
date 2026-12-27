export module vge:resource_manager;

import std;
import :asset;
import :jobs;

export namespace vge {

enum class ResourceType : int {
    All     = 0,
    Model   = 1,
    Texture = 2,
    Hdri    = 3,
    Audio   = 4,
    Scene   = 5,
    Shader  = 6,
    Other   = 7,
};

enum class ResourceStatus : int {
    Unloaded = 0,
    Loading  = 1,
    Loaded   = 2,
    Modified = 3,
    Failed   = 4,
};

inline const char* resourceTypeName(ResourceType t) noexcept {
    switch (t) {
        case ResourceType::All:     return "全部";
        case ResourceType::Model:   return "模型";
        case ResourceType::Texture: return "贴图";
        case ResourceType::Hdri:    return "天空盒";
        case ResourceType::Audio:   return "音频";
        case ResourceType::Scene:   return "场景";
        case ResourceType::Shader:  return "着色器";
        case ResourceType::Other:   return "其他";
    }
    return "其他";
}

inline const char* resourceStatusName(ResourceStatus s) noexcept {
    switch (s) {
        case ResourceStatus::Unloaded: return "未加载";
        case ResourceStatus::Loading:  return "加载中";
        case ResourceStatus::Loaded:   return "已加载";
        case ResourceStatus::Modified: return "待热重载";
        case ResourceStatus::Failed:   return "失败";
    }
    return "未加载";
}

inline ResourceType classifyResourceType(const std::filesystem::path& path) {
    std::string ext = path.extension().string();
    std::ranges::transform(ext, ext.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });

    if (ext == ".gltf" || ext == ".glb" || ext == ".obj" || ext == ".m2" ||
        ext == ".wmo" || ext == ".adt" || ext == ".skin" || ext == ".fbx") {
        return ResourceType::Model;
    }
    if (ext == ".png" || ext == ".jpg" || ext == ".jpeg" || ext == ".blp" ||
        ext == ".tga" || ext == ".bmp" || ext == ".dds") {
        return ResourceType::Texture;
    }
    if (ext == ".hdr" || ext == ".exr") {
        return ResourceType::Hdri;
    }
    if (ext == ".wav" || ext == ".mp3" || ext == ".ogg" || ext == ".flac") {
        return ResourceType::Audio;
    }
    if (ext == ".vgescene" || ext == ".json") {
        return ResourceType::Scene;
    }
    if (ext == ".spv" || ext == ".vert" || ext == ".frag" || ext == ".comp" || ext == ".glsl") {
        return ResourceType::Shader;
    }
    return ResourceType::Other;
}

inline std::string formatByteSize(std::uint64_t bytes) {
    const double b = static_cast<double>(bytes);
    if (bytes >= 1024ull * 1024ull * 1024ull) {
        return std::format("{:.2f} GB", b / (1024.0 * 1024.0 * 1024.0));
    }
    if (bytes >= 1024ull * 1024ull) {
        return std::format("{:.2f} MB", b / (1024.0 * 1024.0));
    }
    if (bytes >= 1024ull) {
        return std::format("{:.1f} KB", b / 1024.0);
    }
    return std::format("{} B", bytes);
}

struct ResourceRoot {
    std::string label;
    std::filesystem::path path;
};

struct ResourceEntry {
    std::uint64_t id = 0;
    std::filesystem::path fullPath;
    std::string displayName;
    std::string relativePath;
    std::string rootLabel;
    ResourceType type = ResourceType::Other;
    ResourceStatus status = ResourceStatus::Unloaded;
    std::uint64_t fileSizeBytes = 0;
    std::int64_t lastWriteTicks = 0;
    std::uint32_t refCount = 0;
    std::uint64_t gpuBytesEstimate = 0;
    std::string lastError;
};

struct ResourceBudgetStats {
    AssetMemorySnapshot assetMem{};
    std::uint64_t totalGpuBytes = 0;
    std::uint64_t budgetBytes = 512ull * 1024ull * 1024ull;
    std::size_t indexedFileCount = 0;
    std::size_t loadedEntryCount = 0;
    std::size_t modifiedEntryCount = 0;
    std::size_t failedEntryCount = 0;
};

class ResourceManager {
public:
    bool addRoot(std::string label, std::filesystem::path rootPath) {
        std::error_code ec;
        if (rootPath.empty() || !std::filesystem::exists(rootPath, ec) || ec) {
            return false;
        }
        auto canon = std::filesystem::weakly_canonical(rootPath, ec);
        const std::filesystem::path normalized = ec ? rootPath.lexically_normal() : canon;
        for (const auto& r : m_roots) {
            if (r.path == normalized) return false;
        }
        m_roots.push_back(ResourceRoot{.label = std::move(label), .path = normalized});
        return true;
    }

    void removeRoot(const std::filesystem::path& rootPath) {
        std::error_code ec;
        auto canon = std::filesystem::weakly_canonical(rootPath, ec);
        const std::filesystem::path normalized = ec ? rootPath.lexically_normal() : canon;
        std::erase_if(m_roots, [&](const ResourceRoot& r) { return r.path == normalized; });
    }

    const std::vector<ResourceRoot>& roots() const noexcept { return m_roots; }

    std::size_t scanAllRoots(std::size_t maxFilesPerRoot = 2500) {
        std::error_code ec;
        std::size_t scanned = 0;

        for (const auto& root : m_roots) {
            if (!std::filesystem::exists(root.path, ec) || ec) {
                ec.clear();
                continue;
            }
            std::size_t rootCount = 0;
            std::filesystem::recursive_directory_iterator it(
                root.path,
                std::filesystem::directory_options::skip_permission_denied,
                ec
            );
            std::filesystem::recursive_directory_iterator end;
            for (; !ec && it != end; it.increment(ec)) {
                const auto& entry = *it;
                const std::string fname = entry.path().filename().string();
                if (!fname.empty() && fname[0] == '.') {
                    if (entry.is_directory(ec)) it.disable_recursion_pending();
                    ec.clear();
                    continue;
                }
                if (!entry.is_regular_file(ec)) {
                    ec.clear();
                    continue;
                }
                if (fname == ".DS_Store" || entry.path().extension() == ".blend1") {
                    continue;
                }
                if (++rootCount > maxFilesPerRoot) break;

                const std::string key = normalizeKey(entry.path());
                const auto fSize = entry.file_size(ec);
                const std::uint64_t sizeBytes = ec ? 0ull : static_cast<std::uint64_t>(fSize);
                ec.clear();
                const auto mtime = entry.last_write_time(ec);
                const std::int64_t ticks = ec ? 0ll : static_cast<std::int64_t>(mtime.time_since_epoch().count());
                ec.clear();

                auto rel = std::filesystem::relative(entry.path(), root.path, ec);
                const std::string relStr = ec ? fname : rel.string();
                ec.clear();

                if (auto found = m_pathToIndex.find(key); found != m_pathToIndex.end()) {
                    auto& existing = m_entries[found->second];
                    existing.fileSizeBytes = sizeBytes;
                    existing.rootLabel = root.label;
                    existing.relativePath = relStr;
                    if ((existing.status == ResourceStatus::Loaded) &&
                        existing.lastWriteTicks != 0 && ticks != existing.lastWriteTicks) {
                        existing.status = ResourceStatus::Modified;
                    }
                    if (existing.status == ResourceStatus::Unloaded || existing.status == ResourceStatus::Failed) {
                        existing.lastWriteTicks = ticks;
                    }
                } else {
                    ResourceEntry re;
                    re.id = ++m_nextId;
                    re.fullPath = entry.path();
                    re.displayName = fname;
                    re.relativePath = relStr;
                    re.rootLabel = root.label;
                    re.type = classifyResourceType(entry.path());
                    re.status = ResourceStatus::Unloaded;
                    re.fileSizeBytes = sizeBytes;
                    re.lastWriteTicks = ticks;
                    m_pathToIndex.emplace(key, m_entries.size());
                    m_entries.push_back(std::move(re));
                }
                ++scanned;
            }
            ec.clear();
        }
        return scanned;
    }

    std::vector<std::uint64_t> detectModifiedAssets() {
        std::vector<std::uint64_t> modifiedIds;
        std::error_code ec;
        for (auto& e : m_entries) {
            if (e.status != ResourceStatus::Loaded && e.status != ResourceStatus::Modified) continue;
            if (!std::filesystem::exists(e.fullPath, ec) || ec) {
                ec.clear();
                continue;
            }
            const auto mtime = std::filesystem::last_write_time(e.fullPath, ec);
            if (ec) {
                ec.clear();
                continue;
            }
            const std::int64_t ticks = static_cast<std::int64_t>(mtime.time_since_epoch().count());
            if (e.lastWriteTicks != 0 && ticks != e.lastWriteTicks) {
                e.status = ResourceStatus::Modified;
                modifiedIds.push_back(e.id);
            }
        }
        return modifiedIds;
    }

    std::uint64_t registerOrGet(const std::filesystem::path& path, std::string_view rootLabel = "外部文件") {
        const std::string key = normalizeKey(path);
        if (auto it = m_pathToIndex.find(key); it != m_pathToIndex.end()) {
            return m_entries[it->second].id;
        }
        std::error_code ec;
        const bool exists = std::filesystem::exists(path, ec) && !ec;
        ec.clear();
        const std::uint64_t sizeBytes = exists ? static_cast<std::uint64_t>(std::filesystem::file_size(path, ec)) : 0ull;
        ec.clear();
        const std::int64_t ticks = exists
            ? static_cast<std::int64_t>(std::filesystem::last_write_time(path, ec).time_since_epoch().count())
            : 0ll;
        ec.clear();

        ResourceEntry re;
        re.id = ++m_nextId;
        re.fullPath = path;
        re.displayName = path.filename().string();
        re.relativePath = re.displayName;
        re.rootLabel = std::string(rootLabel);
        re.type = classifyResourceType(path);
        re.status = ResourceStatus::Unloaded;
        re.fileSizeBytes = sizeBytes;
        re.lastWriteTicks = ticks;
        const std::uint64_t id = re.id;
        m_pathToIndex.emplace(key, m_entries.size());
        m_entries.push_back(std::move(re));
        return id;
    }

    void markLoading(const std::filesystem::path& path) {
        auto& e = ensureMutable(path);
        e.status = ResourceStatus::Loading;
        e.lastError.clear();
    }

    void markLoaded(const std::filesystem::path& path, std::uint64_t gpuBytes = 0) {
        auto& e = ensureMutable(path);
        std::error_code ec;
        if (std::filesystem::exists(path, ec) && !ec) {
            e.fileSizeBytes = static_cast<std::uint64_t>(std::filesystem::file_size(path, ec));
            ec.clear();
            e.lastWriteTicks = static_cast<std::int64_t>(std::filesystem::last_write_time(path, ec).time_since_epoch().count());
        }
        e.status = ResourceStatus::Loaded;
        ++e.refCount;
        if (gpuBytes > 0) e.gpuBytesEstimate = gpuBytes;
        e.lastError.clear();
    }

    void markFailed(const std::filesystem::path& path, std::string error) {
        auto& e = ensureMutable(path);
        e.status = ResourceStatus::Failed;
        e.lastError = std::move(error);
    }

    void releaseRef(const std::filesystem::path& path) {
        const std::string key = normalizeKey(path);
        if (auto it = m_pathToIndex.find(key); it != m_pathToIndex.end()) {
            auto& e = m_entries[it->second];
            if (e.refCount > 0) --e.refCount;
        }
    }

    std::size_t releaseUnusedEntries() {
        std::size_t resetCount = 0;
        for (auto& e : m_entries) {
            if (e.refCount == 0 && (e.status == ResourceStatus::Loaded || e.status == ResourceStatus::Failed || e.status == ResourceStatus::Modified)) {
                e.status = ResourceStatus::Unloaded;
                e.gpuBytesEstimate = 0;
                e.lastError.clear();
                ++resetCount;
            }
        }
        return resetCount;
    }

    void preloadFileAsync(
        JobSystem& jobs,
        const std::filesystem::path& path,
        std::function<void(std::filesystem::path)> onMainThreadReady
    ) {
        markLoading(path);
        jobs.submit(path.filename().string(), [path, &jobs, cb = std::move(onMainThreadReady)]() mutable {
            if (std::ifstream f(path, std::ios::binary); f) {
                std::vector<char> scratch(1024 * 1024);
                while (f.read(scratch.data(), static_cast<std::streamsize>(scratch.size()))) {}
            }
            jobs.enqueueMainThread([path, cb = std::move(cb)]() mutable {
                if (cb) cb(path);
            });
        });
    }

    const ResourceEntry* findById(std::uint64_t id) const noexcept {
        for (const auto& e : m_entries) {
            if (e.id == id) return &e;
        }
        return nullptr;
    }

    const ResourceEntry* findByPath(const std::filesystem::path& path) const noexcept {
        const std::string key = normalizeKey(path);
        if (auto it = m_pathToIndex.find(key); it != m_pathToIndex.end()) {
            return &m_entries[it->second];
        }
        return nullptr;
    }

    std::vector<const ResourceEntry*> query(
        ResourceType typeFilter = ResourceType::All,
        std::string_view search = {},
        bool loadedOnly = false
    ) const {
        std::string needle(search);
        std::ranges::transform(needle, needle.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });

        std::vector<const ResourceEntry*> out;
        out.reserve(m_entries.size());
        for (const auto& e : m_entries) {
            if (typeFilter != ResourceType::All && e.type != typeFilter) continue;
            if (loadedOnly && e.status != ResourceStatus::Loaded && e.status != ResourceStatus::Modified) continue;
            if (!needle.empty()) {
                std::string hayName = e.displayName;
                std::string hayRel = e.relativePath;
                std::ranges::transform(hayName, hayName.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
                std::ranges::transform(hayRel, hayRel.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
                if (hayName.find(needle) == std::string::npos && hayRel.find(needle) == std::string::npos) {
                    continue;
                }
            }
            out.push_back(&e);
        }

        auto statusRank = [](ResourceStatus s) noexcept -> int {
            switch (s) {
                case ResourceStatus::Modified: return 0;
                case ResourceStatus::Loading:  return 1;
                case ResourceStatus::Loaded:   return 2;
                case ResourceStatus::Failed:   return 3;
                case ResourceStatus::Unloaded: return 4;
            }
            return 5;
        };

        std::ranges::sort(out, [&](const ResourceEntry* a, const ResourceEntry* b) {
            const int ra = statusRank(a->status);
            const int rb = statusRank(b->status);
            if (ra != rb) return ra < rb;
            if (a->type != b->type) return static_cast<int>(a->type) < static_cast<int>(b->type);
            return a->displayName < b->displayName;
        });
        return out;
    }

    ResourceBudgetStats computeStats(const AssetManager* assets = nullptr) const noexcept {
        ResourceBudgetStats st{};
        st.budgetBytes = m_budgetBytes;
        st.indexedFileCount = m_entries.size();
        for (const auto& e : m_entries) {
            if (e.status == ResourceStatus::Loaded) ++st.loadedEntryCount;
            else if (e.status == ResourceStatus::Modified) { ++st.loadedEntryCount; ++st.modifiedEntryCount; }
            else if (e.status == ResourceStatus::Failed) ++st.failedEntryCount;
        }
        if (assets) {
            st.assetMem = assets->memorySnapshot();
            st.totalGpuBytes = st.assetMem.meshBytes + st.assetMem.textureBytes + st.assetMem.materialBytes;
        } else {
            for (const auto& e : m_entries) {
                st.totalGpuBytes += e.gpuBytesEstimate;
            }
        }
        return st;
    }

    void setBudgetBytes(std::uint64_t bytes) noexcept {
        m_budgetBytes = std::max<std::uint64_t>(16ull * 1024ull * 1024ull, bytes);
    }

private:
    static std::string normalizeKey(const std::filesystem::path& path) {
        std::error_code ec;
        auto canon = std::filesystem::weakly_canonical(path, ec);
        return (ec ? path.lexically_normal() : canon).string();
    }

    ResourceEntry& ensureMutable(const std::filesystem::path& path) {
        const std::uint64_t id = registerOrGet(path);
        const std::string key = normalizeKey(path);
        if (auto it = m_pathToIndex.find(key); it != m_pathToIndex.end()) {
            return m_entries[it->second];
        }
        for (auto& e : m_entries) {
            if (e.id == id) return e;
        }
        return m_entries.back();
    }

    std::vector<ResourceRoot> m_roots;
    std::vector<ResourceEntry> m_entries;
    std::unordered_map<std::string, std::size_t> m_pathToIndex;
    std::uint64_t m_nextId = 0;
    std::uint64_t m_budgetBytes = 512ull * 1024ull * 1024ull;
};

} // namespace vge
