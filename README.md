# Adaptive ERS 2026

**[Development specification, revision 2.3](docs/SPECIFICATION.md)** · 12 December 2026

## 0.8.0 development preview

**Use offline single-player only.** Apply ERS strategies and Include AI drivers are enabled by default. Turn off Apply ERS strategies to collect stock laps first. This preview has automated tests and still needs matched runs in game.

- Race and Qualify share one energy budget across straights and corners. The planner favours early straight acceleration and leaves more charge for later straights when corner demand is high.
- The learner accepts signed power during recovery and an exact track-length reading at the timing line. Native recovery stays under game control.
- The addon checks the reported grid, local caution and pit signals, telemetry freshness and restoration of the previous gear setting. A second detected human driver blocks deployment adjustments.
- The [trace comparison tool](tools/compare_traces.py) compares stock and active speed, power and SOC by distance.

## Driver controls

The addon adds **ERS STRATEGY** below the game's ERS row on the Car Settings MFD. Use the normal MFD left/right controls to select a strategy for your car. Race is the default. The addon supports offline races, sprints and qualifying sessions for cars reporting a 2026 ERS.

| MFD selection | Finish target with default settings | Driving behaviour |
| --- | --- | --- |
| CHARGE | 80% | Withholds eligible electrical assist below the upper target so normal recovery can build charge. Above the target it permits spending the surplus. |
| RACE | 30% | Budgets assist against charge, the planned reserve and any learned straight ahead. |
| QUALIFY | 15% | Uses the minimum reserve as its finish target and makes more assist available on an accelerating straight from the first flying lap. |

You can select Charge on a Bahrain out-lap and switch to Qualify before the final corner. The MFD selection takes effect at the next controller sample, nominally within 0.1 seconds. At 50% charge on an unlearned full-throttle straight, the default targets request 0% of the eligible native deployment in Charge, 80% in Race and 100% in Qualify. Those percentages multiply the game's positive deployment setting in that gear. Actual power depends on the car and the game.

**AI opponents** select independently. In a race each car chooses Charge at or below its minimum and returns to Race when it reaches its race finish target. In qualifying the reported driver status selects Charge for an out-lap or in-lap and Qualify for a flying lap. Missing qualifying phase or AI takeover of the player's car leaves deployment to the game.

## How the profile develops

- Set minimum SOC, maximum SOC and race finish SOC in Addon Settings. Defaults are 15%, 80% and 30%. The planner clamps the finish target to the band. The first-lap estimate uses battery charge and driver inputs on every supported circuit.
- The learner records 16 net-energy sections and 128 distance cells per car and native ERS mode. After three complete, uninterrupted laps in a mode, repeated straight running gives an estimate of distance and time to the end of the straight. A straight crossing the timing line is budgeted to the line and replanned on the next lap.
- After three valid laps between four observed timing-line crossings in the same native mode, look for `plan_source=weighted_lap` in the status log. Each car learns independently. Changing native mode during a lap discards that lap. Controlled laps count too.
- The planner gives a straight a weight tapering from 1.25 to 0.75, other full-throttle sections 0.42 and partial throttle 0.22. It credits 80% of the average battery gain under braking still ahead. Each request is limited to the charge currently above the finish target and to the native setting.
- Until the profile has usable straight and corner data, the previous charge and distance logic remains available. Three unadjusted laps also establish a stock net-energy forecast for that fallback.
- Tapering can begin when the available energy would run out before the budgeted straight ends. No fixed Bahrain corner or distance triggers clipping. Charge and timing-line targets depend on available native recovery and the driver's choices.

## What the addon changes

The controller reads the selected MFD row and uses Swofty's per-car handling layers on positive Medium or Hotlap deployment in the current forward gear. Scales range from zero to stock power in 5% steps. The game supplies the braking recovery, electrical power limits and per-lap allowances. Native Overtake (raw mode 2), None and unrecognised modes receive no layer.

Braking, lifting below half throttle, entering the pits, a caution, pausing, ending the session or losing valid telemetry releases the adjustment. The controller checks the car handle, role, field identity and immediate readback. Release failures are retried before reusing a layer. Core layers follow vehicle slots across rebuilds, so the addon also watches car rebuild/reset events. Swofty exposes no independent 2026 Boost activation signal. Its interaction with a Medium or Hotlap gear cell and the effect on actual AI pace still need an offline game run.

**Enable adaptive ERS and telemetry** is the master switch. Turn off **Apply ERS strategies** to record stock laps and compare the strategy estimates. **Include AI drivers** controls opponents independently. A missing MFD row leaves the player on native deployment. Missing car operations or an unavailable session, pause or resume subscription limit the addon to observation. With control on, the addon checks all racer identities even if AI control is off. An incomplete racer count, a conflicting player ID or a detected human opponent blocks adjustments. These checks cannot prove a session is offline. Keep online play out of scope.

In `swofty/loader.log`, per-car records include the strategy, finish target, requested scale, layer status and confirmed applied scale. `active` means the core returned the scaled gear value. `cleanup_pending` means restoration is still being checked and the displayed scale is unknown. The energy and map records show observed net joules and projected section-end SOC. Optional manual track profiles, the shadow reduction calculation and the field probe provide diagnostics.

## Capture a clipping or AI pace comparison

1. In an offline session, enable **Record controller-rate ERS trace**. Leave **Trace vehicle ID** at **-1** for your car. For an opponent, enable **Include AI drivers** and select the vehicle's `car` ID from the normal status log. An ID identifies a vehicle slot within that session.
2. For a stock run, turn off **Apply ERS strategies** before starting the capture. For the comparison, repeat with it on, matching circuit, setup, fuel, tyres, weather, AI difficulty and native ERS mode. On Bahrain, compare the same lap distance from the final corner to Turn 1. Record when you press Boost separately.
3. Filter `swofty/loader.log` for `[adaptive-ers-trace]`. Each accepted poll for the selected car writes one row, nominally 10 Hz. Capture stops at 6,000 rows (about ten minutes at 10 Hz). For another capture, leave the toggle off for at least one controller poll with observation enabled, then turn it on again.

Align runs by lap and `dist_m`. The snapshot records actual deployment and recovery **before** the controller processes that sample. `prior_scale` is the addon's last known scale for the slot on entry to the decision. `requested_scale` is the planner's estimate, including in stock runs. `layer` and `applied_scale` describe the result for subsequent physics updates. A `cleanup_pending` scale or unavailable request is reported as NaN. `budget`, `corner_adjusted` and `reserve_limited` explain how the planner chose the request. A power drop with native scale still needs comparison with the stock run. Paused, stale or rejected snapshots produce gaps. Use `seq`, monotonic wall time `t_s`, session generation and participant ID to spot discontinuities.

### Compare two captures

Save one capture per file. Use the same circuit, driver, car slot, session type and battery capacity for both runs. With Python 3.9 or newer, run the following from the source checkout. Use the lap numbers shown in the logs.

```sh
python tools/compare_traces.py stock.log active.log --lap 4 --active-lap 5 --csv comparison.csv
```

Omit `--active-lap` for the same lap number. Omit `--csv` for a console summary only. The CSV path must be new. The tool reads 0.7.1 and 0.8.0 traces and compares each eligible active sample to the nearest stock sample within 10 m, matching forward gear and native Medium or Hotlap. It requires two consecutive samples with at least 90% throttle, at most 2% brake and a gap of at most 0.25 s. It skips shifts and mode changes, and rejects mixed sessions, rewinds and unconfirmed layer states. Compare each side of the start/finish line using its own lap number.

The speed difference is active minus stock. `prior_scale` and `prior_budget` refer to the preceding decision. `geometry_floor` means that present charge gave the straight a larger share than the stock forecast. The trace adds the control gate, budget in joules, horizon in seconds and the game's cumulative energy counters where available. A negative power reading releases the adjustment. The summary cannot establish causation or lap-time parity. Check fuel, traffic, tyres, Boost and corner exit speed.

## Install and build

Use Swofty Launcher **1.10.86 or newer**. The build pins the **1.10.93** SDK. Swofty documents working MFD left/right input on its reference build and Steam 1.0.145. Other builds may display a row without accepting input. [Swofty MFD support](https://launcher.swofty.net/reference/std/mfd.html)

Download [Adaptive-ERS-2026-0.8.0-preview.zip](https://github.com/L0G4NN/F125-ERS-Deployement/releases/download/v0.8.0-preview/Adaptive-ERS-2026-0.8.0-preview.zip) from the [preview release](https://github.com/L0G4NN/F125-ERS-Deployement/releases/tag/v0.8.0-preview). Install with `swofty addons install Adaptive-ERS-2026-0.8.0-preview.zip` and enable **Adaptive ERS 2026** in your profile. The GitHub source archives omit the compiled Windows DLL.

Use CMake and a C++20 compiler to run the portable tests. CMake includes the log comparison tests when it finds Python 3.9 or newer. Providing `SWOFTY_SDK_INCLUDE` also builds the gear-layer tests. On Windows use ClangCL with the SDK to build the DLL and the registered addon callback tests.

```sh
cmake -S . -B build -DSWOFTY_SDK_INCLUDE=/path/to/sdk/include
cmake --build build --config Release
ctest --test-dir build -C Release --output-on-failure
```

`profiles/track_profiles.txt` holds optional manual profiles for the older medium-mode shadow diagnostic. Each track/mode must cover the whole lap in order. The automatic strategies work with the supplied empty profile. The portable kinetic-energy and authority models remain available in the regression suite. [Swofty car physics](https://launcher.swofty.net/std/systems/car-physics.html)
