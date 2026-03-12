/**
 * benchmark_sdl2.cpp
 *
 * Benchmarks the SDL2 direct audio mixing approach that will replace
 * MLT++ in Synfig Studio's SoundProcessor.
 *
 * Measures the same operations as benchmark_mlt.cpp but using:
 *   - No pipeline objects (no Producers, Filters, Tractors, Consumers)
 *   - Direct PCM buffer manipulation
 *   - SDL audio callback for mixing
 *
 * Measures:
 *   1. Setup time    — load N sounds into memory and prepare mixer state
 *   2. Mix time      — time for one mixer callback pass over N sounds
 *                      (this is what happens every ~11ms during playback)
 *
 * Build:  cmake .. && make benchmark_sdl2
 * Run:    ./benchmark_sdl2 [path/to/audio.wav]
 */

#include <iostream>
#include <iomanip>
#include <chrono>
#include <vector>
#include <string>
#include <cstring>
#include <algorithm>
#include <atomic>
#include <mutex>

#include <SDL2/SDL.h>

// ── Config ────────────────────────────────────────────────────────────────────

static const int RUNS         = 50;
static const int BUFFER_BYTES = 4096; // bytes per mix callback (typical SDL buffer)
static const std::vector<int> SOUND_COUNTS = {1, 3, 5, 10};

// ── Helpers ───────────────────────────────────────────────────────────────────

using Clock  = std::chrono::high_resolution_clock;
using Micros = std::chrono::microseconds;

static long long elapsed_us(Clock::time_point start, Clock::time_point end) {
    return std::chrono::duration_cast<Micros>(end - start).count();
}

// ── Sound track — replaces Mlt::Producer + Filter + Playlist ─────────────────
//
// This is the entire "object" needed per sound in the SDL approach.
// Compare to MLT which needs: Producer + Filter + Playlist + Tractor +
//   Multitrack + Transition + Field (7 objects per sound).

struct SoundTrack {
    Uint8*   buf;           // raw PCM data (loaded once by SDL_LoadWAV)
    Uint32   len;           // total bytes
    Uint32   position;      // current read position in bytes
    float    volume;        // 0.0 to 1.0  (replaces Mlt::Filter "volume")
    Uint32   delay_bytes;   // silence prefix in bytes (replaces Mlt::Playlist blank)
    bool     active;

    SoundTrack() : buf(nullptr), len(0), position(0),
                   volume(1.0f), delay_bytes(0), active(false) {}

    ~SoundTrack() {
        if (buf) SDL_FreeWAV(buf);
    }

    // no copy
    SoundTrack(const SoundTrack&) = delete;
    SoundTrack& operator=(const SoundTrack&) = delete;

    // move only
    SoundTrack(SoundTrack&& o) noexcept
        : buf(o.buf), len(o.len), position(o.position),
          volume(o.volume), delay_bytes(o.delay_bytes), active(o.active)
    { o.buf = nullptr; }
};

// ── Mixer state — replaces SoundProcessor::Internal ──────────────────────────

struct MixerState {
    std::vector<SoundTrack> tracks;
    Uint32 position_clock = 0; // always ticking — replaces the fake MLT tone track
    std::mutex mtx;
};

// ── The SDL audio callback — this is the ENTIRE mixing pipeline ───────────────
//
// Compare to MLT: Consumer pulls → Tractor traverses → Transition mixes →
//   Filter scales → Producer reads.
// Here: one loop. No objects. No pipeline traversal.

static void SDLCALL audio_callback(void* userdata, Uint8* stream, int len) {
    auto* state = static_cast<MixerState*>(userdata);
    std::lock_guard<std::mutex> lock(state->mtx);

    // zero output (silence)
    memset(stream, 0, len);

    Sint16* out     = reinterpret_cast<Sint16*>(stream);
    int     samples = len / sizeof(Sint16);

    for (auto& track : state->tracks) {
        if (!track.active) continue;

        // delay: skip this track until the clock passes its start offset
        // (replaces Mlt::Playlist::blank())
        if (state->position_clock < track.delay_bytes) continue;

        if (track.position >= track.len) continue;

        Sint16* src          = reinterpret_cast<Sint16*>(track.buf + track.position);
        Uint32  remaining    = track.len - track.position;
        int     avail_samples = std::min((int)(remaining / sizeof(Sint16)), samples);

        // mix: volume scale + add into output
        // (replaces Mlt::Filter "volume" + Mlt::Transition "mix combine=1")
        for (int i = 0; i < avail_samples; i++) {
            int mixed = out[i] + static_cast<int>(src[i] * track.volume);
            // clamp to Sint16 range
            out[i] = static_cast<Sint16>(
                std::max(-32768, std::min(32767, mixed))
            );
        }

        track.position += avail_samples * sizeof(Sint16);
    }

    // clock always advances — replaces the fake MLT tone Producer
    state->position_clock += len;
}

// ── Load a WAV file into a SoundTrack ────────────────────────────────────────

static bool load_sound(
    SoundTrack&        track,
    const std::string& filename,
    const SDL_AudioSpec& device_spec,
    float volume     = 0.8f,
    float delay_sec  = 0.1f)
{
    SDL_AudioSpec file_spec;
    Uint8*  raw_buf = nullptr;
    Uint32  raw_len = 0;

    if (!SDL_LoadWAV(filename.c_str(), &file_spec, &raw_buf, &raw_len)) {
        std::cerr << "SDL_LoadWAV failed: " << SDL_GetError() << "\n";
        return false;
    }

    // Convert file format to device format if needed
    SDL_AudioCVT cvt;
    int need_cvt = SDL_BuildAudioCVT(
        &cvt,
        file_spec.format, file_spec.channels, file_spec.freq,
        device_spec.format, device_spec.channels, device_spec.freq
    );

    if (need_cvt < 0) {
        std::cerr << "SDL_BuildAudioCVT failed: " << SDL_GetError() << "\n";
        SDL_FreeWAV(raw_buf);
        return false;
    }

    if (need_cvt > 0) {
        cvt.len = raw_len;
        cvt.buf = new Uint8[cvt.len * cvt.len_mult];
        memcpy(cvt.buf, raw_buf, raw_len);
        SDL_FreeWAV(raw_buf);
        SDL_ConvertAudio(&cvt);
        track.buf = cvt.buf;
        track.len = cvt.len_cvt;
    } else {
        track.buf = raw_buf;
        track.len = raw_len;
    }

    track.position   = 0;
    track.volume     = volume;
    track.active     = true;

    // delay in bytes = seconds * sample_rate * channels * bytes_per_sample
    int bytes_per_sample = SDL_AUDIO_BITSIZE(device_spec.format) / 8;
    track.delay_bytes = static_cast<Uint32>(
        delay_sec * device_spec.freq * device_spec.channels * bytes_per_sample
    );

    return true;
}

// ── Stats helpers ─────────────────────────────────────────────────────────────

struct Stats {
    long long avg;
    long long min_val;
    long long max_val;
};

static Stats compute_stats(const std::vector<long long>& s) {
    long long sum = 0, mn = s[0], mx = s[0];
    for (auto v : s) { sum += v; mn = std::min(mn,v); mx = std::max(mx,v); }
    return { sum / (long long)s.size(), mn, mx };
}

// ── Benchmark 1: Setup time ───────────────────────────────────────────────────
// Measures: open SDL device + load N sounds into memory

static long long bench_setup(const std::string& filename, int n_sounds) {
    SDL_Init(SDL_INIT_AUDIO);

    MixerState state;

    SDL_AudioSpec want{}, got{};
    want.freq     = 44100;
    want.format   = AUDIO_S16LSB;
    want.channels = 2;
    want.samples  = BUFFER_BYTES / 4;
    want.callback = audio_callback;
    want.userdata = &state;

    auto start = Clock::now();

    SDL_AudioDeviceID dev = SDL_OpenAudioDevice(nullptr, 0, &want, &got, 0);

    state.tracks.resize(n_sounds);
    for (int i = 0; i < n_sounds; i++)
        load_sound(state.tracks[i], filename, got, 0.8f, 0.1f * i);

    auto end = Clock::now();

    SDL_CloseAudioDevice(dev);
    SDL_Quit();

    return elapsed_us(start, end);
}

// ── Benchmark 2: Mix callback time ───────────────────────────────────────────
// Measures: one pass of the mixer callback over N active sounds
// This is the operation that runs every ~11ms during playback

static long long bench_mix_callback(const std::string& filename, int n_sounds) {
    SDL_Init(SDL_INIT_AUDIO);

    MixerState state;

    SDL_AudioSpec want{}, got{};
    want.freq     = 44100;
    want.format   = AUDIO_S16LSB;
    want.channels = 2;
    want.samples  = BUFFER_BYTES / 4;
    want.callback = audio_callback;
    want.userdata = &state;

    SDL_AudioDeviceID dev = SDL_OpenAudioDevice(nullptr, 0, &want, &got, 0);

    // load sounds — not timed
    state.tracks.resize(n_sounds);
    for (int i = 0; i < n_sounds; i++)
        load_sound(state.tracks[i], filename, got, 0.8f, 0.0f);

    // simulate one callback call manually — no SDL thread involved
    std::vector<Uint8> output(BUFFER_BYTES, 0);

    auto start = Clock::now();
    audio_callback(&state, output.data(), BUFFER_BYTES);
    auto end   = Clock::now();

    SDL_CloseAudioDevice(dev);
    SDL_Quit();

    return elapsed_us(start, end);
}

// ── Main ─────────────────────────────────────────────────────────────────────

int main(int argc, char* argv[]) {

    std::string filename = (argc > 1) ? argv[1] : "test.wav";

    std::cout << "\n";
    std::cout << "╔══════════════════════════════════════════════════════╗\n";
    std::cout << "║         SDL2 Direct Audio Backend Benchmark          ║\n";
    std::cout << "║  Proposed replacement for MLT++ in Synfig            ║\n";
    std::cout << "╚══════════════════════════════════════════════════════╝\n";
    std::cout << "\n";
    std::cout << "  Audio file : " << filename << "\n";
    std::cout << "  Runs/test  : " << RUNS << "\n";
    std::cout << "  Buffer     : " << BUFFER_BYTES << " bytes\n";
    std::cout << "  Sounds     : ";
    for (int n : SOUND_COUNTS) std::cout << n << " ";
    std::cout << "\n\n";

    // ── Table 1: Setup time ───────────────────────────────────────────────────
    std::cout << "[ Setup Time — open device + load N sounds into memory ]\n";
    std::cout << "  (no pipeline objects created — just SDL device + buffers)\n\n";
    std::cout << std::left
              << std::setw(10) << "Sounds"
              << std::setw(14) << "Avg (us)"
              << std::setw(14) << "Min (us)"
              << std::setw(14) << "Max (us)"
              << "Objects created\n";
    std::cout << std::string(66, '-') << "\n";

    for (int n : SOUND_COUNTS) {
        std::vector<long long> samples;
        samples.reserve(RUNS);
        for (int r = 0; r < RUNS; r++)
            samples.push_back(bench_setup(filename, n));

        auto s = compute_stats(samples);
        // SDL: 1 device + N SoundTrack structs (just memory, no framework objects)
        int objects = 1 + n;

        std::cout << std::left
                  << std::setw(10) << n
                  << std::setw(14) << s.avg
                  << std::setw(14) << s.min_val
                  << std::setw(14) << s.max_val
                  << objects << " objects (1 device + " << n << " buffers)\n";
    }

    std::cout << "\n";

    // ── Table 2: Mix callback time ────────────────────────────────────────────
    std::cout << "[ Mix Callback Time — one mixer pass over N sounds ]\n";
    std::cout << "  (this runs every ~11ms during playback — the hot path)\n\n";
    std::cout << std::left
              << std::setw(10) << "Sounds"
              << std::setw(14) << "Avg (us)"
              << std::setw(14) << "Min (us)"
              << std::setw(14) << "Max (us)\n";
    std::cout << std::string(52, '-') << "\n";

    for (int n : SOUND_COUNTS) {
        std::vector<long long> samples;
        samples.reserve(RUNS);
        for (int r = 0; r < RUNS; r++)
            samples.push_back(bench_mix_callback(filename, n));

        auto s = compute_stats(samples);
        std::cout << std::left
                  << std::setw(10) << n
                  << std::setw(14) << s.avg
                  << std::setw(14) << s.min_val
                  << std::setw(14) << s.max_val
                  << "\n";
    }

    std::cout << "\n";
    std::cout << "Note: compare these numbers with benchmark_mlt output.\n";
    std::cout << "      The mix callback is the complete replacement for\n";
    std::cout << "      MLT's Producer→Filter→Playlist→Tractor→Transition\n";
    std::cout << "      chain. Same audio result. No framework objects.\n\n";

    return 0;
}
