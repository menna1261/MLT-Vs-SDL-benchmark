/**
 * benchmark_mlt.cpp
 *
 * Benchmarks the MLT++ audio mixing pipeline — specifically the operations
 * that SoundProcessor::addSound() performs in Synfig Studio's soundprocessor.cpp.
 *
 * This benchmark mirrors the exact MLT object construction found in:
 *   synfig-core/src/synfig/soundprocessor.cpp
 *
 * Measures:
 *   1. Chain setup time   — time to build the nested Tractor chain for N sounds
 *   2. Consumer start time — time to create sdl_audio Consumer and start playback
 *
 * Build:  cmake .. && make benchmark_mlt
 * Run:    ./benchmark_mlt [path/to/audio.wav]
 */

#include <iostream>
#include <iomanip>
#include <chrono>
#include <vector>
#include <string>
#include <cmath>
#include<thread>
#include <Mlt.h>

// ── Config ────────────────────────────────────────────────────────────────────

static const int RUNS = 50;
static const std::vector<int> SOUND_COUNTS = {1, 3, 5, 10};

// ── Helpers ───────────────────────────────────────────────────────────────────

using Clock    = std::chrono::high_resolution_clock;
using Micros   = std::chrono::microseconds;

static long long elapsed_us(Clock::time_point start, Clock::time_point end) {
    return std::chrono::duration_cast<Micros>(end - start).count();
}

// ── Replicates SoundProcessor::addSound() exactly ────────────────────────────
//
// This function is a direct copy of the MLT chain construction logic from
// synfig-core/src/synfig/soundprocessor.cpp::addSound()
// so the benchmark reflects the real Synfig workload.

static Mlt::Producer* build_mlt_chain(
    Mlt::Profile& profile,
    const std::string& filename,
    int n_sounds,
    double volume = 0.8,
    int delay_frames = 10)
{
    // Step 1 — Create the fake infinite tone track (exact copy from soundprocessor.cpp)
    // This exists only to keep MLT's Consumer alive after sounds finish.
    Mlt::Producer* last_track = new Mlt::Producer(profile, "tone");
    last_track->set("frequency", 1.0);
    last_track->set("level", -1000000.0); // silent

    for (int i = 0; i < n_sounds; i++) {

        // Step 2 — Create Producer from audio file (avformat first, vorbis fallback)
        Mlt::Producer* track = new Mlt::Producer(
            profile,
            (std::string("avformat:") + filename).c_str()
        );

        if (!track->get_producer() || track->get_length() <= 0) {
            delete track;
            track = new Mlt::Producer(
                profile,
                (std::string("vorbis:") + filename).c_str()
            );
            if (!track->get_producer() || track->get_length() <= 0) {
                delete track;
                continue;
            }
        }

        // Step 3 — Attach volume Filter
        Mlt::Filter* filter = new Mlt::Filter(profile, "volume");
        filter->set("gain", volume);
        track->attach(*filter);

        // Step 4 — Wrap in Playlist with silence prefix (the delay)
        Mlt::Playlist* playlist = new Mlt::Playlist(profile);
        playlist->blank(delay_frames);
        playlist->append(*track);
        delete track;

        // Step 5 — Combine with existing chain via Tractor + mix Transition
        Mlt::Tractor* tractor = new Mlt::Tractor();

        Mlt::Multitrack* multitrack = tractor->multitrack();
        multitrack->connect(*last_track, 0);
        multitrack->connect(*playlist,   1);
        delete multitrack;

        Mlt::Transition transition(profile, "mix");
        transition.set("combine", 1);
        Mlt::Field* field = tractor->field();
        field->plant_transition(transition, 0, 1);
        delete field;

        delete last_track;
        last_track = tractor;
        // Result: last_track is now Tractor(previous_chain, new_sound)
        // Every sound adds one more nesting level.
    }

    return last_track;
}

// ── Benchmark 1: Chain setup time ────────────────────────────────────────────

static long long bench_chain_setup(
    const std::string& filename,
    int n_sounds)
{
    Mlt::Factory::init();
    Mlt::Profile profile;

    auto start = Clock::now();
    Mlt::Producer* chain = build_mlt_chain(profile, filename, n_sounds);
    auto end   = Clock::now();

    delete chain;
    Mlt::Factory::close();

    return elapsed_us(start, end);
}

// ── Benchmark 2: Consumer creation + playback start ──────────────────────────

static long long bench_consumer_start(
    const std::string& filename,
    int n_sounds)
{
    Mlt::Factory::init();
    Mlt::Profile profile;

    // Build chain first — not part of this measurement
    Mlt::Producer* chain = build_mlt_chain(profile, filename, n_sounds);

    // TIME: only Consumer creation and start
    auto start = Clock::now();

    Mlt::Consumer* consumer = new Mlt::Consumer(profile, "sdl_audio");
    consumer->connect(*chain);
    consumer->start();

    // Let it produce a few frames so the measurement is real
   
    std::this_thread::sleep_for(std::chrono::milliseconds(30));

    consumer->stop();
    auto end = Clock::now();

    delete consumer;
    delete chain;
    Mlt::Factory::close();

    return elapsed_us(start, end);
}

// ── Stats helpers ─────────────────────────────────────────────────────────────

struct Stats {
    long long avg;
    long long min_val;
    long long max_val;
};

static Stats compute_stats(const std::vector<long long>& samples) {
    long long sum = 0, mn = samples[0], mx = samples[0];
    for (auto v : samples) {
        sum += v;
        mn = std::min(mn, v);
        mx = std::max(mx, v);
    }
    return { sum / (long long)samples.size(), mn, mx };
}

// ── Main ─────────────────────────────────────────────────────────────────────

int main(int argc, char* argv[]) {

    std::string filename = (argc > 1) ? argv[1] : "test.wav";

    std::cout << "\n";
    std::cout << "╔══════════════════════════════════════════════════════╗\n";
    std::cout << "║         MLT++ Audio Backend Benchmark                ║\n";
    std::cout << "║  Mirrors SoundProcessor::addSound() from Synfig      ║\n";
    std::cout << "╚══════════════════════════════════════════════════════╝\n";
    std::cout << "\n";
    std::cout << "  Audio file : " << filename << "\n";
    std::cout << "  Runs/test  : " << RUNS << "\n";
    std::cout << "  Sounds     : ";
    for (int n : SOUND_COUNTS) std::cout << n << " ";
    std::cout << "\n\n";

    // ── Table 1: Chain Setup ──────────────────────────────────────────────────
    std::cout << "[ Chain Setup Time — building nested Tractor chain ]\n";
    std::cout << "  (Producer + Filter + Playlist + Tractor per sound)\n\n";
    std::cout << std::left
              << std::setw(10) << "Sounds"
              << std::setw(14) << "Avg (us)"
              << std::setw(14) << "Min (us)"
              << std::setw(14) << "Max (us)"
              << "MLT objects created\n";
    std::cout << std::string(66, '-') << "\n";

    for (int n : SOUND_COUNTS) {
        std::vector<long long> samples;
        samples.reserve(RUNS);
        for (int r = 0; r < RUNS; r++)
            samples.push_back(bench_chain_setup(filename, n));

        auto s = compute_stats(samples);
        // Each sound: Producer + Filter + Playlist + Tractor = 4 objects
        // Plus 1 tone Producer at base, plus Multitrack + Field + Transition per sound
        int objects = 1 + (n * 7);

        std::cout << std::left
                  << std::setw(10) << n
                  << std::setw(14) << s.avg
                  << std::setw(14) << s.min_val
                  << std::setw(14) << s.max_val
                  << objects << " MLT objects\n";
    }

    std::cout << "\n";

    // ── Table 2: Consumer Start ───────────────────────────────────────────────
    std::cout << "[ Consumer Start Time — create sdl_audio Consumer + start() ]\n";
    std::cout << "  (this is what set_playing(true) triggers)\n\n";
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
            samples.push_back(bench_consumer_start(filename, n));

        auto s = compute_stats(samples);
        std::cout << std::left
                  << std::setw(10) << n
                  << std::setw(14) << s.avg
                  << std::setw(14) << s.min_val
                  << std::setw(14) << s.max_val
                  << "\n";
    }

    std::cout << "\n";
    std::cout << "Note: compare these numbers with benchmark_sdl2 output.\n";
    std::cout << "      The SDL2 mixer does the same audio work with no\n";
    std::cout << "      pipeline objects — just a loop over PCM buffers.\n\n";

    return 0;
}
