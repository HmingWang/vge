export module vge:jobs;

import std;

export namespace vge {

// Lightweight multi-threaded Job System for asynchronous asset parsing & background tasks
// while keeping Vulkan GPU uploads safely on the main render thread via pumpMainThread().
class JobSystem {
public:
    explicit JobSystem(std::uint32_t workerCount = 0) {
        const std::uint32_t hw = std::thread::hardware_concurrency();
        const std::uint32_t count = (workerCount > 0) ? workerCount : std::max(2u, hw > 1 ? hw - 1 : 2u);
        m_workers.reserve(count);
        for (std::uint32_t i = 0; i < count; ++i) {
            m_workers.emplace_back([this]() { workerLoop(); });
        }
    }

    ~JobSystem() {
        {
            std::scoped_lock lock(m_mutex);
            m_stop = true;
        }
        m_cv.notify_all();
        for (auto& t : m_workers) {
            if (t.joinable()) t.join();
        }
    }

    JobSystem(const JobSystem&) = delete;
    JobSystem& operator=(const JobSystem&) = delete;

    // Schedules a background task with an optional UI status label
    void submit(std::string label, std::function<void()> task) {
        {
            std::scoped_lock lock(m_mutex);
            m_activeJobs.fetch_add(1, std::memory_order_relaxed);
            m_currentLabel = std::move(label);
            m_tasks.push(std::move(task));
        }
        m_cv.notify_one();
    }

    // Schedules a callback to execute safely on the main thread (e.g., Vulkan GPU buffer/image upload)
    void enqueueMainThread(std::function<void()> fn) {
        std::scoped_lock lock(m_mainMutex);
        m_mainQueue.push(std::move(fn));
    }

    // Drains queued main-thread callbacks (call once per frame on the render thread)
    void pumpMainThread(std::uint32_t maxPerFrame = 8) {
        std::uint32_t executed = 0;
        while (executed < maxPerFrame) {
            std::function<void()> fn;
            {
                std::scoped_lock lock(m_mainMutex);
                if (m_mainQueue.empty()) break;
                fn = std::move(m_mainQueue.front());
                m_mainQueue.pop();
            }
            if (fn) fn();
            ++executed;
        }
    }

    std::uint32_t pendingJobCount() const noexcept {
        return m_activeJobs.load(std::memory_order_relaxed);
    }

    bool isBusy() const noexcept {
        return pendingJobCount() > 0;
    }

    std::string activeTaskLabel() const {
        std::scoped_lock lock(m_mutex);
        return m_activeJobs.load(std::memory_order_relaxed) > 0 ? m_currentLabel : std::string{};
    }

    std::size_t workerCount() const noexcept { return m_workers.size(); }

private:
    void workerLoop() {
        while (true) {
            std::function<void()> task;
            {
                std::unique_lock lock(m_mutex);
                m_cv.wait(lock, [this]() { return m_stop || !m_tasks.empty(); });
                if (m_stop && m_tasks.empty()) return;
                task = std::move(m_tasks.front());
                m_tasks.pop();
            }
            try {
                if (task) task();
            } catch (const std::exception& e) {
                std::println(std::cerr, "[VGE JobSystem] Worker exception: {}", e.what());
            }
            m_activeJobs.fetch_sub(1, std::memory_order_relaxed);
        }
    }

    mutable std::mutex m_mutex;
    std::condition_variable m_cv;
    std::queue<std::function<void()>> m_tasks;
    std::string m_currentLabel;
    bool m_stop = false;
    std::atomic<std::uint32_t> m_activeJobs{0};
    std::vector<std::thread> m_workers;

    std::mutex m_mainMutex;
    std::queue<std::function<void()>> m_mainQueue;
};

} // namespace vge
