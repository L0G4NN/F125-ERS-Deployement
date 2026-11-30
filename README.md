# Adaptive ERS 2026 — 0.1.0 first pass

Standalone source preview for F1 25 via Swofty. Observation only; no game memory or physics writes. The native ERS system remains authoritative. The first pass includes a portable C++20 controller, circuit profiles, regression tests and a Swofty adapter.

## Build and test

`cmake -S . -B build && cmake --build build && ctest --test-dir build --output-on-failure`

Windows DLL: configure with `-DSWOFTY_SDK_INCLUDE=C:/path/to/sdk/include`, build Release and copy `adaptive_ers.dll` to `native/`. Use the matching installed SDK. Windows integration and gameplay remain untested. Test only offline.

## Configuration

`profiles/track_profiles.txt`: exact internal track name, length in metres, `medium`, start/end lap fractions, priority [0,1], expected net battery drain in joules (negative for charge). Cover [0,1] continuously. No real profiles are calibrated yet. Shadow mode is off by default and assumes raw mode 1 means medium and no boost is active; hypothetical output only.

## Development gates

1. Verify live mode semantics, telemetry units, flags and AI pace against stock.
2. Learn circuit and per-car energy forecasts from clean laps.
3. Verify a supported deployment/harvest write binding and native fallback before introducing any gameplay changes.
4. Add per-mode profiles and graphical circuit editor; validate clipping and AI performance offline.

SDK: https://github.com/Swofty-Developments/SwoftyLauncher
