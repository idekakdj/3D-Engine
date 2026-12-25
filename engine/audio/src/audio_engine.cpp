// audio_engine.cpp — AudioEngine on miniaudio's high-level ma_engine.
#include "aether/audio/audio_engine.h"

#include "aether/core/log.h"
#include "aether/core/paths.h"

#include <miniaudio.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <iterator>
#include <mutex>
#include <string>
#include <system_error>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#if defined(__linux__)
#    include <dlfcn.h>
#endif

namespace aether::audio {

namespace {

// libasound prints a page of diagnostics to stderr while probing a machine without a sound card;
// mute it while the device opens (no device is a normal situation, reported by one info log).
class QuietAlsa {
public:
#if defined(__linux__)
    QuietAlsa() {
        library_ = dlopen("libasound.so.2", RTLD_NOW);
        if (library_ != nullptr) {
            set_ = reinterpret_cast<SetHandler>(dlsym(library_, "snd_lib_error_set_handler"));
        }
        if (set_ != nullptr) {
            set_(&discard);
        }
    }
    ~QuietAlsa() {
        if (set_ != nullptr) {
            set_(nullptr); // ALSA's default
        }
        if (library_ != nullptr) {
            dlclose(library_);
        }
    }

private:
    using Handler    = void (*)(const char*, int, const char*, int, const char*, ...);
    using SetHandler = int (*)(Handler);
    static void discard(const char*, int, const char*, int, const char*, ...) {}
    void*      library_ = nullptr;
    SetHandler set_     = nullptr;
#endif
};

constexpr std::array<const char*, kAudioGroupCount> kGroupNames{ "master", "music", "sfx", "ui" };

// Non-finite values from scripts or files must never reach the mixer.
f32 finite_or(f32 v, f32 fallback) { return std::isfinite(v) ? v : fallback; }
f32 gain(f32 v) { return std::clamp(finite_or(v, 0.0f), 0.0f, 16.0f); }
f32 speed(f32 v) { return std::clamp(finite_or(v, 1.0f), 0.01f, 16.0f); }
bool finite(const Vec3& v) { return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z); }

// content_root / path, or empty when `path` is absolute or escapes the root.
std::filesystem::path resolve(const std::filesystem::path& root, std::string_view path) {
    const std::filesystem::path rel =
        std::filesystem::path(std::u8string(path.begin(), path.end())).lexically_normal();
    if (rel.empty() || rel.is_absolute() || rel.has_root_name() || rel.has_root_directory() || *rel.begin() == "..") {
        return {};
    }
    return root / rel;
}

// Wide paths on Windows so non-ASCII project folders work.
ma_result init_decoder(const std::filesystem::path& file, ma_decoder& decoder) {
#ifdef _WIN32
    return ma_decoder_init_file_w(file.c_str(), nullptr, &decoder);
#else
    return ma_decoder_init_file(file.c_str(), nullptr, &decoder);
#endif
}

ma_result init_sound(ma_engine& engine, const std::filesystem::path& file, ma_uint32 flags, ma_sound_group* group,
                     ma_sound& sound) {
#ifdef _WIN32
    return ma_sound_init_from_file_w(&engine, file.c_str(), flags, group, nullptr, &sound);
#else
    return ma_sound_init_from_file(&engine, file.c_str(), flags, group, nullptr, &sound);
#endif
}

} // namespace

const char* group_name(AudioGroup group) {
    const auto i = static_cast<usize>(group);
    return i < kAudioGroupCount ? kGroupNames[i] : kGroupNames[0];
}

std::optional<AudioGroup> group_from_name(std::string_view name) {
    for (u32 i = 0; i < kAudioGroupCount; ++i) {
        if (name == kGroupNames[i]) {
            return static_cast<AudioGroup>(i);
        }
    }
    return std::nullopt;
}

struct AudioEngine::Impl {
    struct Clip {
        std::filesystem::path     file;
        ClipInfo                  info;
        std::unique_ptr<ma_sound> cache; // never started: keeps the decoded data referenced
    };
    struct Voice {
        std::unique_ptr<ma_sound> sound; // null: free slot
        u32  generation = 0;
        i32  priority   = 0;
        u64  order      = 0;
        AudioGroup group = AudioGroup::Sfx;
        bool loop       = false;
        bool paused     = false;
        bool preview    = false;
    };

    AudioConfig config;
    ma_context  context{};
    ma_engine   engine{};
    bool        has_context = false;
    bool        has_engine  = false;
    bool        device      = false;
    std::array<ma_sound_group, kAudioGroupCount> groups{}; // [0] (master) unused: the engine
    std::array<f32, kAudioGroupCount>            group_volumes{ 1.0f, 1.0f, 1.0f, 1.0f };

    std::unordered_map<std::string, Clip> clips;
    std::unordered_set<std::string>       warned;
    std::vector<Voice>                    voices;
    std::vector<f32>                      scratch;
    f64                                   pending_frames = 0.0;
    u64                                   next_order     = 0;
    bool                                  suspended      = false;
    mutable std::mutex                    mutex;

    // Mixes into `out` (mutex held). 0 when a device owns the mix.
    u32 mix(std::span<f32> out) {
        std::fill(out.begin(), out.end(), 0.0f);
        if (device || !has_engine || out.size() < 2) {
            return 0;
        }
        const u64 frames = out.size() / 2;
        ma_engine_read_pcm_frames(&engine, out.data(), frames, nullptr);
        return static_cast<u32>(frames);
    }

    bool init_device() {
        // Every backend except miniaudio's null one, so "no device" is detected, not hidden.
        static constexpr ma_backend kBackends[] = { ma_backend_wasapi, ma_backend_dsound,     ma_backend_winmm,
                                                    ma_backend_coreaudio, ma_backend_sndio,   ma_backend_audio4,
                                                    ma_backend_oss,    ma_backend_pulseaudio, ma_backend_alsa,
                                                    ma_backend_aaudio, ma_backend_opensl,     ma_backend_webaudio };
        if (ma_context_init(kBackends, static_cast<ma_uint32>(std::size(kBackends)), nullptr, &context) != MA_SUCCESS) {
            return false;
        }
        has_context             = true;
        ma_engine_config engine_config = ma_engine_config_init();
        engine_config.pContext  = &context;
        if (ma_engine_init(&engine_config, &engine) != MA_SUCCESS) {
            ma_context_uninit(&context);
            has_context = false;
            return false;
        }
        return true;
    }

    void init() {
        if (config.output == AudioOutput::Device) {
            [[maybe_unused]] QuietAlsa quiet;
            device = init_device();
        }
        has_engine = device;
        if (!has_engine) {
            ma_engine_config engine_config = ma_engine_config_init();
            engine_config.noDevice   = MA_TRUE;
            engine_config.channels   = 2;
            engine_config.sampleRate = std::max(config.sample_rate, 8000u);
            has_engine               = ma_engine_init(&engine_config, &engine) == MA_SUCCESS;
            if (!has_engine) {
                AE_LOG_WARN("Audio", "cannot create the mixer; audio is disabled");
                return;
            }
            if (config.output == AudioOutput::Device) {
                AE_LOG_INFO("Audio", "no sound device; running silently");
            }
        }
        for (u32 i = 1; i < kAudioGroupCount; ++i) {
            if (ma_sound_group_init(&engine, MA_SOUND_FLAG_NO_SPATIALIZATION, nullptr, &groups[i]) != MA_SUCCESS) {
                AE_LOG_WARN("Audio", "cannot create the {} group", kGroupNames[i]);
            }
        }
    }

    void shutdown() {
        for (Voice& v : voices) {
            release(v);
        }
        for (auto& [name, clip] : clips) {
            if (clip.cache) {
                ma_sound_uninit(clip.cache.get());
            }
        }
        clips.clear();
        if (has_engine) {
            for (u32 i = 1; i < kAudioGroupCount; ++i) {
                ma_sound_group_uninit(&groups[i]);
            }
            ma_engine_uninit(&engine);
            has_engine = false;
        }
        if (has_context) {
            ma_context_uninit(&context);
            has_context = false;
        }
    }

    ma_sound_group* group_node(AudioGroup g) {
        const auto i = static_cast<usize>(g);
        return i > 0 && i < kAudioGroupCount ? &groups[i] : nullptr;
    }

    void warn_once(const std::string& path, const char* why) {
        if (warned.insert(path).second) {
            AE_LOG_WARN("Audio", "cannot play '{}': {}", path, why);
        }
    }

    Result<Clip*> load(std::string_view path) {
        const std::string key(path);
        if (!has_engine) {
            return Error{ ErrorCode::NotInitialized, "audio is disabled" };
        }
        if (const auto it = clips.find(key); it != clips.end()) {
            return &it->second;
        }
        const auto fail = [&](ErrorCode code, const char* why) -> Result<Clip*> {
            warn_once(key, why);
            return Error{ code, "cannot load '" + key + "': " + why };
        };
        Clip clip;
        clip.file = resolve(config.content_root, path);
        if (clip.file.empty()) {
            return fail(ErrorCode::InvalidArgument, "path must be relative to the content folder");
        }
        std::error_code ec;
        if (!std::filesystem::is_regular_file(clip.file, ec)) {
            return fail(ErrorCode::NotFound, "file not found");
        }
        ma_decoder decoder;
        if (init_decoder(clip.file, decoder) != MA_SUCCESS) {
            return fail(ErrorCode::Unsupported, "not a readable WAV, OGG, MP3 or FLAC file");
        }
        ma_uint64 frames = 0;
        if (ma_decoder_get_length_in_pcm_frames(&decoder, &frames) != MA_SUCCESS) {
            frames = 0;
        }
        clip.info.channels    = decoder.outputChannels;
        clip.info.sample_rate = decoder.outputSampleRate;
        ma_decoder_uninit(&decoder);
        clip.info.duration = clip.info.sample_rate != 0
                                 ? static_cast<f32>(static_cast<f64>(frames) / clip.info.sample_rate)
                                 : 0.0f;
        // Unknown length: judge by size (compressed audio above this is music, not an effect).
        clip.info.streamed = frames != 0 ? clip.info.duration > config.stream_seconds
                                         : std::filesystem::file_size(clip.file, ec) > (1u << 20);
        if (!clip.info.streamed) {
            clip.cache = std::make_unique<ma_sound>();
            if (init_sound(engine, clip.file, MA_SOUND_FLAG_DECODE, nullptr, *clip.cache) != MA_SUCCESS) {
                return fail(ErrorCode::Unsupported, "decoding failed");
            }
        }
        warned.erase(key);
        return &clips.emplace(key, std::move(clip)).first->second;
    }

    Voice* find(SoundHandle h) {
        if (!h.is_valid() || h.index() >= voices.size()) {
            return nullptr;
        }
        Voice& v = voices[h.index()];
        return v.sound && v.generation == h.generation() ? &v : nullptr;
    }

    static bool finished(const Voice& v) { return !v.loop && ma_sound_at_end(v.sound.get()) == MA_TRUE; }

    static void release(Voice& v) {
        if (v.sound) {
            ma_sound_uninit(v.sound.get());
            v.sound.reset();
            v.generation = (v.generation + 1u) & 0xFFu;
        }
    }

    // Starts or stops the ma_sound according to the pause state (the cursor is kept).
    void apply_run_state(Voice& v) {
        const bool run = !v.paused && (v.preview || !suspended);
        if (run && !finished(v)) {
            ma_sound_start(v.sound.get());
        } else {
            ma_sound_stop(v.sound.get());
        }
    }

    // A free slot, stealing if the limit is reached. Returns voices.size() when refused.
    usize acquire_slot(i32 priority) {
        const usize limit = std::clamp<usize>(config.max_voices, 1, SoundHandle::kIndexMask);
        usize       free  = voices.size();
        for (usize i = 0; i < voices.size(); ++i) {
            if (voices[i].sound && finished(voices[i])) {
                release(voices[i]);
            }
            if (!voices[i].sound && free == voices.size()) {
                free = i;
            }
        }
        if (free < voices.size()) {
            return free;
        }
        if (voices.size() < limit) {
            voices.emplace_back();
            return voices.size() - 1;
        }
        const auto victim = std::min_element(voices.begin(), voices.end(), [](const Voice& a, const Voice& b) {
            if (a.priority != b.priority) {
                return a.priority < b.priority;
            }
            if (a.loop != b.loop) {
                return b.loop;
            }
            return a.order < b.order;
        });
        if (victim->priority > priority) {
            return voices.size();
        }
        release(*victim);
        return static_cast<usize>(victim - voices.begin());
    }
};

AudioEngine::AudioEngine(AudioConfig config) : impl_(std::make_unique<Impl>()) {
    impl_->config = std::move(config);
    if (impl_->config.content_root.empty()) {
        impl_->config.content_root = paths::content_dir();
    }
    impl_->init();
}

AudioEngine::~AudioEngine() { impl_->shutdown(); }

bool AudioEngine::has_device() const { return impl_->device; }

Result<ClipInfo> AudioEngine::load(std::string_view path) {
    const std::scoped_lock lock(impl_->mutex);
    auto clip = impl_->load(path);
    if (!clip) {
        return clip.error();
    }
    return (*clip)->info;
}

SoundHandle AudioEngine::play(std::string_view path, const PlayParams& params) {
    const std::scoped_lock lock(impl_->mutex);
    Impl& s    = *impl_;
    auto  clip = s.load(path);
    if (!clip) {
        return {};
    }
    const usize slot = s.acquire_slot(params.priority);
    if (slot >= s.voices.size()) {
        return {};
    }
    Impl::Voice& v     = s.voices[slot];
    auto         sound = std::make_unique<ma_sound>();
    const ma_uint32 flags = (*clip)->info.streamed ? MA_SOUND_FLAG_STREAM : MA_SOUND_FLAG_DECODE;
    if (init_sound(s.engine, (*clip)->file, flags, s.group_node(params.group), *sound) != MA_SUCCESS) {
        s.warn_once(std::string(path), "playback failed");
        return {};
    }
    v.sound    = std::move(sound);
    v.priority = params.priority;
    v.order    = s.next_order++;
    v.group    = params.group;
    v.loop     = params.loop;
    v.paused   = false;
    v.preview  = params.preview;

    ma_sound* snd = v.sound.get();
    ma_sound_set_volume(snd, gain(params.volume));
    ma_sound_set_pitch(snd, speed(params.pitch));
    ma_sound_set_looping(snd, params.loop ? MA_TRUE : MA_FALSE);
    ma_sound_set_doppler_factor(snd, 0.0f);
    ma_sound_set_attenuation_model(snd, ma_attenuation_model_linear);
    const f32 min_d = std::max(finite_or(params.min_distance, 1.0f), 0.0f);
    ma_sound_set_min_distance(snd, min_d);
    ma_sound_set_max_distance(snd, std::max(finite_or(params.max_distance, 50.0f), min_d + 0.001f));
    const bool spatial = params.position && finite(*params.position);
    ma_sound_set_spatialization_enabled(snd, spatial ? MA_TRUE : MA_FALSE);
    if (spatial) {
        ma_sound_set_position(snd, params.position->x, params.position->y, params.position->z);
    }
    s.apply_run_state(v);
    return SoundHandle(static_cast<u32>(slot), v.generation);
}

void AudioEngine::stop(SoundHandle sound) {
    const std::scoped_lock lock(impl_->mutex);
    if (Impl::Voice* v = impl_->find(sound)) {
        Impl::release(*v);
    }
}

void AudioEngine::stop_all(bool include_preview) {
    const std::scoped_lock lock(impl_->mutex);
    for (Impl::Voice& v : impl_->voices) {
        if (include_preview || !v.preview) {
            Impl::release(v);
        }
    }
}

void AudioEngine::set_paused(SoundHandle sound, bool paused) {
    const std::scoped_lock lock(impl_->mutex);
    if (Impl::Voice* v = impl_->find(sound)) {
        v->paused = paused;
        impl_->apply_run_state(*v);
    }
}

void AudioEngine::set_volume(SoundHandle sound, f32 volume) {
    const std::scoped_lock lock(impl_->mutex);
    if (Impl::Voice* v = impl_->find(sound)) {
        ma_sound_set_volume(v->sound.get(), gain(volume));
    }
}

void AudioEngine::set_pitch(SoundHandle sound, f32 pitch) {
    const std::scoped_lock lock(impl_->mutex);
    if (Impl::Voice* v = impl_->find(sound)) {
        ma_sound_set_pitch(v->sound.get(), speed(pitch));
    }
}

void AudioEngine::set_loop(SoundHandle sound, bool loop) {
    const std::scoped_lock lock(impl_->mutex);
    if (Impl::Voice* v = impl_->find(sound); v != nullptr && v->loop != loop) {
        v->loop = loop;
        ma_sound_set_looping(v->sound.get(), loop ? MA_TRUE : MA_FALSE);
    }
}

void AudioEngine::set_position(SoundHandle sound, const Vec3& position) {
    const std::scoped_lock lock(impl_->mutex);
    if (Impl::Voice* v = impl_->find(sound); v != nullptr && finite(position)) {
        ma_sound_set_spatialization_enabled(v->sound.get(), MA_TRUE);
        ma_sound_set_position(v->sound.get(), position.x, position.y, position.z);
    }
}

void AudioEngine::set_spatial(SoundHandle sound, bool spatial) {
    const std::scoped_lock lock(impl_->mutex);
    if (Impl::Voice* v = impl_->find(sound)) {
        ma_sound_set_spatialization_enabled(v->sound.get(), spatial ? MA_TRUE : MA_FALSE);
    }
}

void AudioEngine::set_distance_range(SoundHandle sound, f32 min_distance, f32 max_distance) {
    const std::scoped_lock lock(impl_->mutex);
    if (Impl::Voice* v = impl_->find(sound)) {
        const f32 min_d = std::max(finite_or(min_distance, 1.0f), 0.0f);
        ma_sound_set_min_distance(v->sound.get(), min_d);
        ma_sound_set_max_distance(v->sound.get(), std::max(finite_or(max_distance, 50.0f), min_d + 0.001f));
    }
}

void AudioEngine::set_group(SoundHandle sound, AudioGroup group) {
    const std::scoped_lock lock(impl_->mutex);
    if (Impl::Voice* v = impl_->find(sound); v != nullptr && v->group != group) {
        v->group             = group;
        ma_sound_group* node = impl_->group_node(group);
        ma_node_attach_output_bus(v->sound.get(), 0,
                                  node != nullptr ? static_cast<ma_node*>(node) : ma_engine_get_endpoint(&impl_->engine),
                                  0);
    }
}

bool AudioEngine::is_alive(SoundHandle sound) const {
    const std::scoped_lock lock(impl_->mutex);
    const Impl::Voice* v = impl_->find(sound);
    return v != nullptr && !Impl::finished(*v);
}

bool AudioEngine::is_playing(SoundHandle sound) const {
    const std::scoped_lock lock(impl_->mutex);
    const Impl::Voice* v = impl_->find(sound);
    return v != nullptr && !Impl::finished(*v) && !v->paused && (v->preview || !impl_->suspended);
}

std::optional<Vec3> AudioEngine::position(SoundHandle sound) const {
    const std::scoped_lock lock(impl_->mutex);
    const Impl::Voice* v = impl_->find(sound);
    if (v == nullptr || ma_sound_is_spatialization_enabled(v->sound.get()) == MA_FALSE) {
        return std::nullopt;
    }
    const ma_vec3f p = ma_sound_get_position(v->sound.get());
    return Vec3(p.x, p.y, p.z);
}

u32 AudioEngine::voice_count() const {
    const std::scoped_lock lock(impl_->mutex);
    return static_cast<u32>(std::count_if(impl_->voices.begin(), impl_->voices.end(), [](const Impl::Voice& v) {
        return v.sound && !Impl::finished(v);
    }));
}

void AudioEngine::set_suspended(bool suspended) {
    const std::scoped_lock lock(impl_->mutex);
    if (impl_->suspended == suspended) {
        return;
    }
    impl_->suspended = suspended;
    for (Impl::Voice& v : impl_->voices) {
        if (v.sound) {
            impl_->apply_run_state(v);
        }
    }
}

void AudioEngine::set_group_volume(AudioGroup group, f32 volume) {
    const std::scoped_lock lock(impl_->mutex);
    const auto i = static_cast<usize>(group);
    if (i >= kAudioGroupCount) {
        return;
    }
    impl_->group_volumes[i] = gain(volume);
    if (!impl_->has_engine) {
        return;
    }
    if (ma_sound_group* node = impl_->group_node(group)) {
        ma_sound_group_set_volume(node, impl_->group_volumes[i]);
    } else {
        ma_engine_set_volume(&impl_->engine, impl_->group_volumes[i]);
    }
}

f32 AudioEngine::group_volume(AudioGroup group) const {
    const std::scoped_lock lock(impl_->mutex);
    const auto i = static_cast<usize>(group);
    return i < kAudioGroupCount ? impl_->group_volumes[i] : 0.0f;
}

void AudioEngine::set_listener(const Vec3& position, const Vec3& forward, const Vec3& up) {
    const std::scoped_lock lock(impl_->mutex);
    if (!impl_->has_engine || !finite(position) || !finite(forward) || !finite(up)) {
        return;
    }
    ma_engine_listener_set_position(&impl_->engine, 0, position.x, position.y, position.z);
    ma_engine_listener_set_direction(&impl_->engine, 0, forward.x, forward.y, forward.z);
    ma_engine_listener_set_world_up(&impl_->engine, 0, up.x, up.y, up.z);
}

void AudioEngine::update(f32 dt) {
    const std::scoped_lock lock(impl_->mutex);
    Impl& s = *impl_;
    for (Impl::Voice& v : s.voices) {
        if (v.sound && Impl::finished(v)) {
            Impl::release(v);
        }
    }
    // Silent fallback: nothing pulls the mix, so advance it by wall time.
    if (s.device || s.config.output == AudioOutput::Offline || !s.has_engine || !(dt > 0.0f)) {
        return;
    }
    s.pending_frames += std::min(dt, 0.25f) * static_cast<f64>(ma_engine_get_sample_rate(&s.engine));
    constexpr u32 kChunk = 1024;
    s.scratch.resize(usize{ kChunk } * 2);
    while (s.pending_frames >= 1.0) {
        const u32 frames = static_cast<u32>(std::min(s.pending_frames, static_cast<f64>(kChunk)));
        s.mix(std::span<f32>(s.scratch.data(), usize{ frames } * 2));
        s.pending_frames -= frames;
    }
}

u32 AudioEngine::render(std::span<f32> out) {
    const std::scoped_lock lock(impl_->mutex);
    return impl_->mix(out);
}

} // namespace aether::audio
