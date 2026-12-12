module;

#include <miniaudio.h>

module vge;

import std;
import :math;
import :audio;

namespace vge {

struct AudioEngine::Impl {
    ma_engine engine{};
    bool initialized = false;
    float masterVol = 0.85f;
    float bgmVol = 0.30f;
    bool muted = false;

    ma_sound bgmSound{};
    bool hasBgm = false;

    struct ActiveVoice {
        std::unique_ptr<ma_sound> sound;
    };
    std::vector<ActiveVoice> voices;
    static constexpr std::size_t kMaxVoices = 24;

    Impl() {
        ma_engine_config cfg = ma_engine_config_init();
        cfg.listenerCount = 1;
        if (ma_engine_init(&cfg, &engine) == MA_SUCCESS) {
            initialized = true;
            ma_engine_set_volume(&engine, masterVol);
        } else {
            // Headless / sandboxed fallback (no audio device available)
            std::println(std::cerr, "[VGE Audio] No audio device available; running in silent mode.");
        }
    }

    ~Impl() {
        if (!initialized) return;
        for (auto& v : voices) {
            if (v.sound) ma_sound_uninit(v.sound.get());
        }
        voices.clear();
        if (hasBgm) {
            ma_sound_uninit(&bgmSound);
            hasBgm = false;
        }
        ma_engine_uninit(&engine);
        initialized = false;
    }

    void reapFinishedVoices() {
        std::erase_if(voices, [](ActiveVoice& v) {
            if (!v.sound) return true;
            if (!ma_sound_is_playing(v.sound.get()) && ma_sound_at_end(v.sound.get())) {
                ma_sound_uninit(v.sound.get());
                return true;
            }
            return false;
        });
    }
};

AudioEngine::AudioEngine() : m_impl(std::make_unique<Impl>()) {}
AudioEngine::~AudioEngine() = default;

bool AudioEngine::isReady() const noexcept { return m_impl->initialized; }

void AudioEngine::setMasterVolume(float volume) {
    m_impl->masterVol = std::clamp(volume, 0.0f, 1.5f);
    if (m_impl->initialized && !m_impl->muted) {
        ma_engine_set_volume(&m_impl->engine, m_impl->masterVol);
    }
}

float AudioEngine::masterVolume() const noexcept { return m_impl->masterVol; }

void AudioEngine::setMuted(bool muted) {
    m_impl->muted = muted;
    if (m_impl->initialized) {
        ma_engine_set_volume(&m_impl->engine, muted ? 0.0f : m_impl->masterVol);
    }
}

bool AudioEngine::isMuted() const noexcept { return m_impl->muted; }

void AudioEngine::updateListener(const Vec3& position, const Vec3& forward, const Vec3& up) {
    if (!m_impl->initialized) return;
    ma_engine_listener_set_position(&m_impl->engine, 0, position.x, position.y, position.z);
    ma_engine_listener_set_direction(&m_impl->engine, 0, forward.x, forward.y, forward.z);
    ma_engine_listener_set_world_up(&m_impl->engine, 0, up.x, up.y, up.z);
}

bool AudioEngine::playBgm(const std::filesystem::path& path, float volume, bool loop) {
    if (!m_impl->initialized || !std::filesystem::exists(path)) return false;
    stopBgm();
    m_impl->bgmVol = std::clamp(volume, 0.0f, 1.5f);
    const ma_uint32 flags = MA_SOUND_FLAG_STREAM | MA_SOUND_FLAG_NO_SPATIALIZATION;
    if (ma_sound_init_from_file(&m_impl->engine, path.c_str(), flags, nullptr, nullptr, &m_impl->bgmSound) != MA_SUCCESS) {
        return false;
    }
    ma_sound_set_looping(&m_impl->bgmSound, loop ? MA_TRUE : MA_FALSE);
    ma_sound_set_volume(&m_impl->bgmSound, m_impl->bgmVol);
    ma_sound_start(&m_impl->bgmSound);
    m_impl->hasBgm = true;
    return true;
}

void AudioEngine::stopBgm() {
    if (m_impl->initialized && m_impl->hasBgm) {
        ma_sound_stop(&m_impl->bgmSound);
        ma_sound_uninit(&m_impl->bgmSound);
        m_impl->hasBgm = false;
    }
}

void AudioEngine::setBgmVolume(float volume) {
    m_impl->bgmVol = std::clamp(volume, 0.0f, 1.5f);
    if (m_impl->initialized && m_impl->hasBgm) {
        ma_sound_set_volume(&m_impl->bgmSound, m_impl->bgmVol);
    }
}

bool AudioEngine::isBgmPlaying() const noexcept {
    return m_impl->initialized && m_impl->hasBgm && ma_sound_is_playing(&m_impl->bgmSound);
}

void AudioEngine::playSfx2D(const std::filesystem::path& path, float volume, float pitch) {
    if (!m_impl->initialized || !std::filesystem::exists(path)) return;
    m_impl->reapFinishedVoices();
    if (m_impl->voices.size() >= Impl::kMaxVoices) {
        ma_sound_uninit(m_impl->voices.front().sound.get());
        m_impl->voices.erase(m_impl->voices.begin());
    }

    auto snd = std::make_unique<ma_sound>();
    const ma_uint32 flags = MA_SOUND_FLAG_DECODE | MA_SOUND_FLAG_NO_SPATIALIZATION;
    if (ma_sound_init_from_file(&m_impl->engine, path.c_str(), flags, nullptr, nullptr, snd.get()) != MA_SUCCESS) {
        return;
    }
    ma_sound_set_volume(snd.get(), std::clamp(volume, 0.0f, 1.5f));
    ma_sound_set_pitch(snd.get(), std::clamp(pitch, 0.5f, 2.0f));
    ma_sound_start(snd.get());
    m_impl->voices.push_back({std::move(snd)});
}

void AudioEngine::playSfx3D(
    const std::filesystem::path& path,
    const Vec3& position,
    float volume,
    float minDistance,
    float maxDistance,
    float pitch
) {
    if (!m_impl->initialized || !std::filesystem::exists(path)) return;
    m_impl->reapFinishedVoices();
    if (m_impl->voices.size() >= Impl::kMaxVoices) {
        ma_sound_uninit(m_impl->voices.front().sound.get());
        m_impl->voices.erase(m_impl->voices.begin());
    }

    auto snd = std::make_unique<ma_sound>();
    const ma_uint32 flags = MA_SOUND_FLAG_DECODE;
    if (ma_sound_init_from_file(&m_impl->engine, path.c_str(), flags, nullptr, nullptr, snd.get()) != MA_SUCCESS) {
        return;
    }
    ma_sound_set_spatialization_enabled(snd.get(), MA_TRUE);
    ma_sound_set_position(snd.get(), position.x, position.y, position.z);
    ma_sound_set_min_distance(snd.get(), minDistance);
    ma_sound_set_max_distance(snd.get(), maxDistance);
    ma_sound_set_volume(snd.get(), std::clamp(volume, 0.0f, 1.5f));
    ma_sound_set_pitch(snd.get(), std::clamp(pitch, 0.5f, 2.0f));
    ma_sound_start(snd.get());
    m_impl->voices.push_back({std::move(snd)});
}

void AudioEngine::update() {
    if (!m_impl->initialized) return;
    m_impl->reapFinishedVoices();
}

std::uint32_t AudioEngine::activeVoiceCount() const noexcept {
    return static_cast<std::uint32_t>(m_impl->voices.size() + (m_impl->hasBgm ? 1 : 0));
}

} // namespace vge
