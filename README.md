# audio-backend-benchmark

Standalone benchmark comparing **MLT++** vs **SDL2** audio mixing performance.

This benchmark supports the Synfig Studio GSoC 2026 project:
**"New Audio Backend (175h)"** — replacing MLT++ with direct SDL2/SDL3.

The MLT benchmark mirrors the exact object construction in
`synfig-core/src/synfig/soundprocessor.cpp::addSound()` so results
reflect the real Synfig workload, not a synthetic test.

---

## What is measured

| Benchmark | MLT++ | SDL2 |
|-----------|-------|------|
| **Setup** | Build nested Tractor chain (Producer + Filter + Playlist + Tractor per sound) | Open SDL device + load N PCM buffers |
| **Playback start** | Create `sdl_audio` Consumer + `start()` | Unpause SDL device (single call) |
| **Mix pass** | Frame pull cascades down entire Tractor tree | One loop over active sound buffers |

---

## Dependencies

**MLT benchmark:**
```
mlt++ (mlt++-7 or mlt++)
```

**SDL2 benchmark:**
```
SDL2 (libsdl2-dev)
```

Install on Ubuntu/Debian:
```bash
sudo apt install libmlt-dev libsdl2-dev
```

Install on Fedora:
```bash
sudo dnf install mlt-devel SDL2-devel
```

---

## Build

```bash
mkdir build && cd build
cmake ..
make
```

CMake will automatically skip whichever benchmark's dependency is missing
and print a warning. Both can be built independently.

---

## Run

You need a WAV audio file to test with. Any WAV file works.

```bash
# Run MLT benchmark
./benchmark_mlt path/to/your/audio.wav

# Run SDL2 benchmark
./benchmark_sdl2 path/to/your/audio.wav

# Run both back to back (if both were built)
make run_all
```

If no file is provided, both benchmarks default to `test.wav` in the
current directory.

---

## Expected output

```
╔══════════════════════════════════════════════════════╗
║         MLT++ Audio Backend Benchmark                ║
║  Mirrors SoundProcessor::addSound() from Synfig      ║
╚══════════════════════════════════════════════════════╝

  Audio file : audio.wav
  Runs/test  : 50
  Sounds     : 1 3 5 10

[ Chain Setup Time — building nested Tractor chain ]
  (Producer + Filter + Playlist + Tractor per sound)

Sounds    Avg (us)      Min (us)      Max (us)      MLT objects created
------------------------------------------------------------------
1         ...           ...           ...           8 MLT objects
3         ...           ...           ...           22 MLT objects
5         ...           ...           ...           36 MLT objects
10        ...           ...           ...           71 MLT objects
```

```
╔══════════════════════════════════════════════════════╗
║         SDL2 Direct Audio Backend Benchmark          ║
║  Proposed replacement for MLT++ in Synfig            ║
╚══════════════════════════════════════════════════════╝

[ Mix Callback Time — one mixer pass over N sounds ]
  (this runs every ~11ms during playback — the hot path)

Sounds    Avg (us)      Min (us)      Max (us)
----------------------------------------------------
1         ...           ...           ...
3         ...           ...           ...
...
```

---

## Why these numbers matter

MLT's Tractor chain grows with each sound added:

```
1 sound  →  1 Tractor  +  7 MLT objects
3 sounds →  3 Tractors + 22 MLT objects
5 sounds →  5 Tractors + 36 MLT objects
```

Each Consumer frame-pull cascades down through the entire tree.
SDL's mixer loop scales linearly with no framework overhead:

```
output[i] = sum of (sound[n][i] * volume[n]) for all active sounds
```

---

## Reproducing results

Results will vary by machine. Run on the same machine back-to-back
for a fair comparison. The relative scaling behavior (how each backend
grows with more sounds) is more meaningful than absolute numbers.
