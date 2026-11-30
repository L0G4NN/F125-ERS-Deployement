# Adaptive ERS 2026 — 0.3.0 development preview

Standalone **source preview**, not a release DLL. The native game remains the sole ERS authority; there are deliberately no game memory writes, hooks that change physics, VTF edits, AI table edits, or input injection. This keeps existing MFD and AI strategy intact. Do not run the older ERS modifier alongside diagnostic baselines; compare stock first.

## Implemented
- Portable controller (C++20) and regression tests. Forecasts minimum projected battery energy to the lap end from a calibrated per-track profile, using joules, and clamps projected charging to capacity.
- Per-car confirmation dwell; low priority alone never triggers a recommendation. Only a predicted reserve deficit plus eligible full-throttle low-priority region yields a hypothetical deployment reduction; no forced harvest. Non-medium/unknown mode, boost, invalid data and rewind reset decisions. No hardcoded FIA power limits or purported regulatory compliance; native game enforces actual limits.
- Read-only Swofty adapter: bounded 32 vehicle ID scan at nominal 10 Hz, logs at 1 Hz, separate player/AI observations. Session, flag, pit, HUD, data-availability and snapshot checks. Only race/sprint sessions; no claims of online eligibility. Test in offline single-player only.
- Swofty ADDON SETTINGS options for observation, AI inclusion, hypothetical mode assumption and controller tuning. No replacement of native MFD mode selector or new hotkey.
- Bounded profile parser; exact internal circuit name and track length (within 2 m); no automatic fallback to another circuit. Profiles loaded once on addon init.

## v0.2.0: observed energy learning
The optional learning setting (on by default) samples actual battery energy at 16 equally spaced distance intervals and linearly interpolates crossings. Only complete laps between two observed start/finish crossings, with unchanged raw ERS mode and continuous valid telemetry, are accepted. Each car and raw mode has its own bounded count, mean and sample standard deviation; no mixing of player and AI or drivers sharing an index. Interrupted observations, stale frames and invalid snapshots clear history conservatively. Mixed-mode laps are discarded; no boost verification is available. The diagnostic log emits one record per completed accepted lap with net_j, mean_j and sd_j arrays, positive for drain. A count of three or more is a useful initial review threshold, not proof of a reliable model. Learning is session-local and does not replace hand-calibrated profiles, infer unconstrained demand, set priorities or modify any game value. Logs from earlier timelines can remain on disk; use session/lap context when analysing them.

The adapter now ignores duplicate fresh snapshots until the freshness limit, verifies the sequence before and after collecting the full car array, and checks participant/control-role identity. It subscribes to both session boundaries. Portable tests run in CI on Linux and Windows. Native SDK build and gameplay remain unverified.

## v0.3.0: authority groundwork and per-mode circuit profiles
Profiles can store separate none, medium, overtake and hotlap maps for each track. Only medium participates in the existing shadow decision; other native modes remain untouched. The optional, default-off ERS field probe logs the runtime API version and, when documented capability permits, read-only field results. The portable authority protocol has fake-backend tests for independent leases, identity reuse, boost, offline gating, acquisition failure and restoration failure. It is not wired to the native addon and cannot write to the game. See [actuator design](docs/authority-design.md).
 
## Build and test
Host tests: `cmake -S . -B build && cmake --build build && ctest --test-dir build --output-on-failure`.

Windows DLL: obtain the **matching installed Swofty release SDK** (directory containing `swofty_api.h` and `swofty/`). Configure on Windows with `cmake -S . -B build -DSWOFTY_SDK_INCLUDE=C:/path/to/sdk/include`, build `cmake --build build --config Release`, and copy `adaptive_ers.dll` to `native/`. Alternatively `zig c++ -target x86_64-windows-gnu -std=c++23 -O2 -shared -I/path/to/sdk/include -o native/adaptive_ers.dll native/src/plugin.cpp`. Validate against that SDK before installing with `swofty addons install .`; enable `l0g4nn.adaptive-ers-2026` and run only an offline test profile. The native adapter has not been compiled against the SDK or run in the game in this environment. Check `swofty/loader.log` for initialization and observed per-car records. Disable the addon to stop all observations.

## Circuit configuration
`profiles/track_profiles.txt` accepts whitespace-separated rows: internal track name, length in metres, mode (`none`, `medium`, `overtake`, `hotlap`), start/end lap fractions, deployment priority [0,1], expected net battery drain over that segment (J; negative = net charge). Rows for each track/mode must cover [0,1] continuously and in order. Default file has comments only. No guessed Bahrain or other circuit calibration is shipped. Exact track key/length are logged when observing a valid session. Editing the file requires restart; use the actual storage file for the active profile, not a different profile. The forecast is a manually calibrated, piecewise linear estimate, not an automatically learned or validated model. Priority >=0.5 protects deployment. Native mode semantics always take precedence; only medium is modelled in this pass.

`shadow_medium_assumption` is off by default. Current SDK docs label raw mode 1 medium but do not establish every 2026 mode or boost state. Turning this option on permits hypothetical model outputs only; it is **not** evidence of a safe binding or a reliable strategy. No live control is possible regardless of this option. The per-car forecast assumes a shared track baseline (not yet per-driver calibration). Proposed watts are not a prediction of actual torque or battery charging.

## Next implementation gates
1. Build against the installed SDK, verify raw telemetry for both player and AI against game traces, including 2026 mode and boost transitions, flags, restart and flashback. Capture stock vs older plugin at matched difficulty, setup, weather and fuel; compare speed, lap times, deployment/harvest, SOC and native mode. The previous plugin source was unavailable, so the original cause is not established.
2. Verify deployment and harvest writers, ownership, invocation order, units, range, lifetime, native fallback and independent Steam/EA build proofs. Swofty documentation explicitly marks these writers and overtake gating unknown. Do not invent offsets or activate unverified writes. Keep boost and player MFD authoritative, AI native attack/defend authoritative.
3. Learn energy budgets per circuit, car and native mode from clean baseline laps; add model confidence, invalidation on strategy change, robust forecast and release hysteresis. Add calibrated FIA/2026 limits once the game model and applicable regulation version are established. Add full per-mode profiles, track-map editor and persistence rather than duplicating native selectors.
4. After a verified write path exists, add one exclusive authority adapter with native passthrough as default; test single player first, then AI, compare baseline lap pace and SOC, verify no high-SOC clipping due to zones alone. Include boost, AI traffic, different sessions, safety car, pit, wet, flashback, missing data, addon disable and other addons. This preview must not be marketed as a clipping fix until A/B validated.

## API references
- https://f1.swofty.net/reference/std/live.html
- https://f1.swofty.net/reference/std/settings.html
- https://f1.swofty.net/reference/std/storage.html
- https://f1.swofty.net/reference/addons/native-plugins.html
- https://f1.swofty.net/std/systems/power-units.html
- https://github.com/Swofty-Developments/SwoftyLauncher (SDK headers checked via repository connector)
