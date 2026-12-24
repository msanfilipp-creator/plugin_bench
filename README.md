# plugin_bench
plugin doctor like program for analyzing my plugins.

**Plugin Bench** is a Mac app that loads one VST3 or Audio Unit effect, opens its own window, and measures what it does to audio. Original design and code, built with [JUCE](https://juce.com) 8.0.15.

## Stage 1 (current)
- Frequency response, left and right
- Harmonics 1 to 10 of a test tone, with the full spectrum
- Accuracy check: built-in processors with known answers, expected vs. measured, run each time the app opens
- No result is drawn if the plugin is silent or sends invalid audio. A caution is shown if it changes over time.

It loads effects only: no instruments, and no Pro Tools (AAX) plugins.

## Building
Needs Apple's Command Line Tools, CMake and Ninja.

```bash
cmake -S . -B build -G Ninja
cmake --build build
ctest --test-dir build --output-on-failure
```

`Tools/package.sh` signs the app for local use and makes `dist/Plugin Bench.zip`, which runs on Apple silicon and Intel Macs with macOS 11 or newer.

## How it measures
- **Frequency response:** a sine sweep at the chosen peak level, output divided by input. It is averaged over five start phases so that distortion and fold-back don't bend the curve. A sixth pass checks that the plugin repeats itself.
- **Harmonics:** a steady tone, measured after two seconds of settling, placed so each harmonic can be read exactly.
- The plugin's audio engine is reset before each measurement. Its controls are left alone.
