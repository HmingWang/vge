export module vge:audio;

import std;
import :math;

export namespace vge {

class AudioEngine {
public:
    AudioEngine();
    ~AudioEngine();

    AudioEngine(const AudioEngine&) = delete;
    AudioEngine& operator=(const AudioEngine&) = delete;

    bool isReady() const noexcept;
    void setMasterVolume(float volume);
    float masterVolume() const noexcept;
    void setMuted(bool muted);
    bool isMuted() const noexcept;

    // Syncs 3D spatial audio listener with camera/player transform
    void updateListener(const Vec3& position, const Vec3& forward, const Vec3& up = {0.0f, 1.0f, 0.0f});

    // Streaming looping 2D background music
    bool playBgm(const std::filesystem::path& path, float volume = 0.30f, bool loop = true);
    void stopBgm();
    void setBgmVolume(float volume);
    bool isBgmPlaying() const noexcept;

    // Fire-and-forget 2D & 3D spatial sound effects (supports .wav, .mp3, .flac)
    void playSfx2D(const std::filesystem::path& path, float volume = 0.75f, float pitch = 1.0f);
    void playSfx3D(
        const std::filesystem::path& path,
        const Vec3& position,
        float volume = 0.85f,
        float minDistance = 2.0f,
        float maxDistance = 45.0f,
        float pitch = 1.0f
    );

    // Cleans up completed one-shot sound voices (call once per frame)
    void update();
    std::uint32_t activeVoiceCount() const noexcept;

private:
    struct Impl;
    std::unique_ptr<Impl> m_impl;
};

} // namespace vge
