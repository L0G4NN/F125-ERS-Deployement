# Adaptive ERS 2026 — 0.6.0 development preview

Development preview for offline observation. The native game remains the sole ERS authority; there are deliberately no game memory writes, hooks that change physics, VTF edits, AI table edits, or input injection. This keeps existing MFD and AI strategy intact. Do not run the older ERS modifier alongside diagnostic baselines; compare stock first.

## Implemented
- Portable controller (C++20) and regression tests. Forecasts minimum projected battery energy to the lap end from a calibrated per-track profile, using joules, and clamps projected charging to capacity.
- Per-car confirmation dwell; low priority alone never triggers a recommendation. Only a predicted reserve deficit plus eligible full-throttle low-priority region yields a hypothetical deployment reduction; no forced harvest. Non-medium/unknown mode, boost, invalid data and rewind reset decisions. No hardcoded FIA power limits or purported regulatory compliance; native game enforces actual limits.
- Read-only Swofty adapter: polls at nominal 10 Hz, reads one vehicle when the player ID is available in player-only mode, otherwise scans up to 32 vehicle IDs, logs at 1 Hz, separate player/AI observations. Session, flag, pit, HUD, data-availability and snapshot checks. Only race/sprint sessions; no claims of online eligibility. Test in offline single-player only.
- Swofty ADDON SETTINGS options for observation, AI inclusion, hypothetical mode assumption and controller tuning. No replacement of native MFD mode selector or new hotkey.
- Bounded profile parser; exact internal circuit name and track length (within 2 m); no automatic fallback to another circuit. Profiles loaded once on addon init.

## v0.2.0: observed energy learning
The optional learning setting (on by default) samples actual battery energy at 16 equally spaced distance intervals and linearly interpolates crossings. Only complete laps between two observed start/finish crossings, with unchanged raw ERS mode and continuous valid telemetry, are accepted. Each car and raw mode has its own bounded count, mean and sample standard deviation; a participant or control-role change resets that vehicle’s history. Where the core supplies the unknown participant ID, same-role vehicle-slot reuse between observations cannot be distinguished. Interrupted observations, stale frames and invalid snapshots clear history conservatively. Mixed-mode laps are discarded; no boost verification is available. The diagnostic log emits one record per completed accepted lap with net_j, mean_j and sd_j arrays, positive for drain. A count of three or more is a useful initial review threshold, not proof of a reliable model. Learning is session-local. The separate medium-mode shadow controller still uses hand-calibrated profiles. Logs from earlier timelines can remain on disk; use session/lap context when analysing them.

The adapter now ignores duplicate fresh snapshots until the freshness limit, verifies the sequence before and after collecting the full car array, and checks participant/control-role identity. It subscribes to both session boundaries. The portable regression suite covers the controller, learner and simulated authority. With SDK headers configured, the Windows build also exercises the addon’s registered frame callback using a simulated live table.

## v0.3.0: authority groundwork and per-mode circuit profiles
Profiles can store separate none, medium, overtake and hotlap maps for each track. Only medium participates in the existing shadow decision; other native modes remain untouched. The optional, default-off ERS field probe logs the runtime API version and, when documented capability permits, read-only field results. The portable authority protocol has fake-backend tests for independent leases, identity reuse, boost, offline gating, acquisition failure and restoration failure. It is not wired to the native addon and cannot write to the game. See [actuator design](docs/authority-design.md).
 
## Learned finish-line forecast

With **Learn observed lap energy** enabled, drive through two start/finish crossings to record the first complete lap. After three accepted laps for the same vehicle and raw ERS mode, its 1 Hz telemetry row includes `learned_laps`, `minimum_soc_pct` and `finish_soc_pct`. The forecast works with the default empty track profile and with the medium-mode shadow setting off.

Both percentages use the current battery charge and assume the car stays in its current mode. The calculation uses the mean observed battery change over each remaining sixteenth of the lap, prorates the current section and applies the empty and full battery limits at every section boundary. The minimum includes the current charge and the predicted section endpoints. A short-lived dip inside a section can be missed.

From the fourth accepted lap in a mode, its completion row also includes `prior_finish_error_j`. This compares the model trained on earlier laps with the measured finish charge before adding the completed lap to the model. A value of `+50000` J means the forecast was 50 kJ too high. A battery capacity change beyond 1 J clears that vehicle’s history. A new session, track name or track length change beyond 2 m clears all vehicle histories. Forecast accuracy across different pace, weather and strategy still needs offline game traces.

## Automatic deployment and harvest map

With lap learning enabled, three accepted laps for a vehicle and raw mode unlock a 16-section battery plan. Set **Minimum planned SOC** (default 15%) and **Finish-line SOC target** (default 30%) in addon settings. The effective finish target is clamped between the minimum and maximum planned SOC. The same algorithm runs independently for player and AI.

For each section the learner supplies its mean net battery change. The planner allocates deployment in observed net-drain sections and credits recovery in observed net-charge sections up to the maximum planned SOC. It scales planned spending across the remaining lap until the projected finish meets the target and limits each section’s spend to charge above the floor. Starting below the floor holds spending until recovery. An unreachable finish target produces zero planned spending and an explicit shortfall. Extra charge allows spending up to the learned baseline.

The loader log prints a whole-lap `[adaptive-ers-map]` row after each qualifying crossing and replans the remaining sections at the regular telemetry log interval. Positive joules mean net deployment, negative joules mean net recovery. A section can contain both braking and acceleration, so a net target describes the change in stored energy across that section. Targets assume the observed mode continues. Section-end setpoints do not guarantee that charge stays above the floor inside a section. The plan is advisory and has no connection to the game's torque or braking controls.

### SOC band and straight length

The default minimum, maximum and finish setpoints are 15%, 80% and 30%. Recovery targets use the observed net charge for each section and stop at the maximum. If the battery is already above the maximum, the planner preserves its actual charge. Deployment draws only on charge above the minimum.

The learner divides the lap into 128 distance cells. A cell counts as straight running when both samples bracketing its midpoint have steering magnitude at most 0.10, throttle at least 90% and brake at most 2%. Adjacent cells meeting that condition on at least two thirds of the accepted laps form an estimated full-throttle stretch. Each vehicle and mode learns its own stretch lengths. Missing steering, an unknown endpoint or a driver who lifts or brakes suppresses the straight advice. The ordinary energy map remains available.

In raw Medium mode on a learned straight the addon estimates seconds remaining from distance divided by current speed. If the straight crosses the timing line, it reports its full length but budgets only to the line, then replans. The spending allowance is the planned positive energy over the remaining stretch plus any spare energy that leaves both the planned minimum and finish target intact, capped by charge above the floor. The advisory wattage is the smaller of this allowance divided by remaining seconds and the car’s reported maximum deployment power multiplied by its position in the SOC band (zero at minimum, one at maximum). This is a battery-energy pacing estimate using a constant-speed approximation. The target, total length and distance remaining appear in the telemetry log.

## Build and test
The Windows job in a successful [regression workflow run](https://github.com/L0G4NN/F125-ERS-Deployement/actions/workflows/tests.yml) provides an installable `Adaptive-ERS-2026-0.6.0-preview` ZIP. Download its artifact and pass the ZIP to `swofty addons install <path-to-zip>`. The archive contains the manifest, tested DLL and circuit profiles.

Host tests: `cmake -S . -B build && cmake --build build && ctest --test-dir build --output-on-failure`.

Windows DLL: obtain the **matching installed Swofty release SDK** (directory containing `swofty_api.h` and `swofty/`). With the Visual Studio C++ Clang tools installed, configure on Windows with `cmake -S . -B build -T ClangCL -DSWOFTY_SDK_INCLUDE=C:/path/to/sdk/include`, build `cmake --build build --config Release`, and copy `adaptive_ers.dll` to `native/`. Alternatively `zig c++ -target x86_64-windows-gnu -std=c++23 -O2 -shared -I/path/to/sdk/include -o native/adaptive_ers.dll native/src/plugin.cpp`. Validate against that SDK before installing with `swofty addons install .`; enable `l0g4nn.adaptive-ers-2026` and run only an offline test profile. The x86-64 DLL was cross-compiled with Zig 0.16.0 against SwoftyLauncher SDK revision `ccb0c7c`. The addon still needs an offline in-game run against the installed release. Check `swofty/loader.log` for initialization and observed per-car records. Disable the addon to stop all observations.

## Circuit configuration
`profiles/track_profiles.txt` accepts whitespace-separated rows: internal track name, length in metres, mode (`none`, `medium`, `overtake`, `hotlap`), start/end lap fractions, deployment priority [0,1], expected net battery drain over that segment (J; negative = net charge). Rows for each track/mode must cover [0,1] continuously and in order. Default file has comments only. No guessed Bahrain or other circuit calibration is shipped. Exact track key/length are logged when observing a valid session. Editing the file requires restart; use the actual storage file for the active profile, not a different profile. The forecast is a manually calibrated, piecewise linear estimate, not an automatically learned or validated model. Priority >=0.5 protects deployment. Native mode semantics always take precedence; only medium is modelled in this pass.

`shadow_medium_assumption` is off by default. Current SDK docs label raw mode 1 medium but do not establish every 2026 mode or boost state. Turning this option on permits hypothetical model outputs only; it is **not** evidence of a safe binding or a reliable strategy. No live control is possible regardless of this option. The manual medium-mode shadow forecast uses a shared track baseline. The learned SOC fields above use each observed vehicle’s own laps. Proposed watts are not a prediction of actual torque or battery charging.

## Player and AI energy handling

The development branch includes a kinetic ERS reference model in `native/src/energy_flow.hpp`. Its inputs are a signed driver or strategy power request, recoverable power at the motor shaft, battery state, efficiencies and remaining lap allowances. A positive request draws from the battery. A negative request recovers available mechanical energy up to the battery headroom. Both use the same vehicle limits and conversion losses for a human or an AI driver. A new lap carries the battery charge forward and starts fresh lap counters. The test values are synthetic.

This model runs in the test suite. The game still controls both cars in the installable preview. Connecting the model to live driving requires a verified way to honour Boost, apply requests to the intended car and validate the torque and battery response for both drivers. Realistic behaviour must be checked against matched offline player and AI laps.

## Next implementation gates
1. Build against the installed SDK and verify raw telemetry for both player and AI against game traces, including 2026 mode and boost transitions, flags, restart and flashback. Capture stock vs older plugin at matched difficulty, setup, weather and fuel; compare speed, lap times, deployment/harvest, SOC and native mode. The previous plugin source was unavailable, so the original cause is not established.
2. Verify deployment and harvest writers, ownership, invocation order, units, range, lifetime, native fallback and independent Steam/EA build proofs. Swofty documentation explicitly marks these writers and overtake gating unknown. Do not invent offsets or activate unverified writes. Keep boost and player MFD authoritative, AI native attack/defend authoritative.
3. Validate the learned forecasts against stock laps and use the logged finish errors to assess uncertainty, strategy changes and release hysteresis. Add calibrated FIA/2026 limits once the game model and applicable regulation version are established. Add full per-mode profiles, track-map editor and persistence rather than duplicating native selectors.
4. After a verified write path exists, add one exclusive authority adapter with native passthrough as default; test single player first, then AI, compare baseline lap pace and SOC, verify no high-SOC clipping due to zones alone. Include boost, AI traffic, different sessions, safety car, pit, wet, flashback, missing data, addon disable and other addons. This preview must not be marketed as a clipping fix until A/B validated.

## API references
- https://f1.swofty.net/reference/std/live.html
- https://f1.swofty.net/reference/std/settings.html
- https://f1.swofty.net/reference/std/storage.html
- https://f1.swofty.net/reference/addons/native-plugins.html
- https://f1.swofty.net/std/systems/power-units.html
- https://github.com/Swofty-Developments/SwoftyLauncher (SDK headers checked via repository connector)
