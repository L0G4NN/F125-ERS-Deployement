# Adaptive ERS 2026

**[Download v0.17.0 for Windows](https://github.com/L0G4NN/F125-ERS-Deployement/releases/download/v0.17.0-preview/Adaptive-ERS-2026-0.17.0-preview.swoftyaddon)** · [ZIP](https://github.com/L0G4NN/F125-ERS-Deployement/releases/download/v0.17.0-preview/Adaptive-ERS-2026-0.17.0-preview.zip) · [Changelog](CHANGELOG.md)

Adaptive ERS manages battery use for the player and AI in F1 25 offline races, sprints and qualifying with 2026 cars. The game controls actual power delivery and recovery.

## Install on Windows

Drop the standalone `.swoftyaddon` or the equivalent ZIP onto the Swofty Launcher Addons page and enable **Adaptive ERS 2026** in your profile. Install only one package. Source archives omit the DLL.

Use **Swofty Launcher 1.13.54 or newer** for the multi-session telemetry fix. CI packages the 1.13.54 SDK build and tests a separate 1.10.93 compatibility build. The manifest retains 1.10.86 as its minimum. Older cores can lack Overtake flags or wide vehicle support. Gameplay compatibility across all intermediate builds remains unverified.

If the strategy row appears but left/right does nothing, check the game build against [Swofty MFD support](https://launcher.swofty.net/reference/std/mfd.html). Input is documented on the reference build and Steam 1.0.145. Include your game and launcher versions when reporting input problems.

**Use offline single-player only.** Apply ERS strategies and Include AI drivers are enabled by default. Turn off Apply ERS strategies to collect stock laps first. This preview has automated tests and still needs matched runs in game.

- **Straight-line assist (experimental)** is enabled by default for both the player and included AI. Supported gear settings can now rise above stock. Switch this off to retain the reduction-only controller.
- A native Overtake interval can contribute to learning the circuit. A pause releases active changes and discards the incomplete lap while preserving completed history on a continuous timeline.
- Search `loader.log` for `[adaptive-ers-clip]` to find sustained recovery under power. Compare matching laps with the [trace tool](tools/compare_traces.py).

## Overtake diagnostics in 0.17

1. Enable UDP telemetry in F1 25 with format **2026**. With Input Overlay 0.7.0 use localhost, port 20777, broadcast off and 60 Hz. Adaptive ERS reads Swofty's existing feed and opens no socket.
2. Enable **Record controller-rate ERS trace**. Keep **Trace vehicle ID** at -1 for the player's detailed trace. Turn on **Include AI drivers** for opponents. For an observation-only run disable **Apply ERS strategies**.
3. Drive an offline qualifying or race session. Use the tools below from the source checkout with Python 3.9 or newer and new CSV filenames.

```sh
python tools/overtake.py loader.log events.csv
python tools/summary.py loader.log summary.csv
```

The event CSV shows observed changes for every included driver with lap, distance, speed, charge and power. The console groups player and AI samples by track, session, generation and control setting. Compare individual drivers in the CSV. Group totals depend on how many cars were included. A change in availability alone never counts as an activation. The game can change flags between polls.

The detailed trace separates `ot_avail` from `ot_active`. Unknown is -1, off is 0 and on is 1. Swofty supplies no per-packet timestamp. A change in the same driver's bits gives evidence of an update. The trace marks the observation `changed` or briefly `recent` and returns to unknown after 250 ms without another change. A constant valid signal can therefore be undercounted. Check `ot_unknown_s` alongside `ot_active_s`. These flags do not identify manual Boost. They never enter the controller or its learning model.

The controller supports 64 vehicle slots on wide cores. Overtake observations require a matching field of at most 24 participants. UDP 2025, missing identity or missing packet 16 leaves this diagnostic unknown. [Read the matching rules](docs/telemetry-capabilities.md).

## Power response in 0.16

Enable **Learn observed lap energy**, **Apply ERS strategies** and **Straight-line assist**. The controller checks how much power the car delivers at the start of a straight and how early it stops deploying. Each car learns separate responses for the native mode (Medium or Hotlap) and strategy (Race or Qualify), by gear, speed and time at full throttle.

When the circuit has a known straight, a modest early bias is available on the first pass in gears 3–6. One verified pass with sustained neutral running can raise the pacing multiplier to 1.30. Matching evidence on two laps raises the limit to 1.75 in Race or 2.25 in Qualify. The budget, residual power, measured lap allowance and native maximum can still lower the request. The multiplier changes timing and cannot force a power level or start harvesting.

The model keeps up to 2,048 verified intervals per car across three laps. Flashbacks discard overwritten intervals. Stopping deployment during a shift, running out of energy or actively recovering cannot establish a sustained neutral cut. A rebuilt car or a driver change starts a new history.

For a comparison, keep circuit, weather, native mode, setup, fuel and tyres fixed. Record separate runs with strategy off, strategy on with assist off, and both on. Aim for three consecutive flying laps with no manual Boost. Compare speed at fixed distances, segment times, SOC at braking and SOC at the line. Repeat for one opponent with **Trace vehicle ID**.

## Driver controls

The addon adds **ERS STRATEGY** below the game's ERS row on the Car Settings MFD. Use the normal MFD left/right controls to select a strategy for your car. Race is the default. The addon supports offline races, sprints and qualifying sessions for cars reporting a 2026 ERS.

| MFD selection | Finish target with default settings | Driving behaviour |
| --- | --- | --- |
| CHARGE | 80% | Withholds eligible electrical assist below the upper target so normal recovery can build charge. Above the target it permits spending the surplus. |
| RACE | 25% | Budgets assist against charge, the planned reserve and any learned straight ahead. |
| QUALIFY | 5% | Uses the minimum reserve as its finish target and makes more assist available on an accelerating straight from the first flying lap. |

With an 80% upper target, Charge requests no eligible positive assist at 75%. At 85% it can spend the five percentage points above target. Setting the minimum reserve to 10% also changes the Qualify target to 10%.

You can select Charge on a Bahrain out-lap and switch to Qualify before the final corner. The MFD selection takes effect at the next controller sample, nominally within 0.1 seconds. Each car tracks a target from its current charge to the finish reserve over the distance left. The target resets each lap and when you switch strategy. At high throttle, a surplus increases demand and a deficit reduces it. Qualify also boosts corner exit demand and spends remaining energy as the timing line approaches.

## Race tactics for the player and AI

Select **Race** in the addon MFD to use automatic tactics in a race or sprint. **Include AI drivers** enables the same decisions for opponents. Each car uses its own measured charge and gaps. The game retains control of native Overtake. Manual Charge and Qualify selections stay separate.

| Situation | Player target | AI target |
|---|---:|---:|
| Normal running | 25% | 15% |
| Prepare for a rival within 1.5 s | 45% soft | 35% soft |
| Attack or defend within 1.0 s, or push with surplus | 15% | 10% |
| Recover after a battle for 2–8 s | 40% soft | 30% soft |
| Penultimate lap | 14% | 9.5% |
| Final lap | 7.5% soft, 5% floor | 7.5% soft, 5% floor |
| Safety car or virtual safety car | Charge towards 80% | Charge towards 80% |

These defaults follow the configured targets. A soft goal changes pacing without increasing the protected reserve. The default battle entry requires at least 25% charge. The car can continue the battle out to 1.3 seconds. Small changes in the nearest rival or short gaps in telemetry are filtered. With no reliable gaps, normal energy and lap decisions remain available.

Normal Push starts at 45% for both cars by default, or 35% if the last two complete controlled laps averaged a gain of at least two percentage points per lap. The planner trims demand on repeated losses. During a confirmed safety car or VSC the controller can only reduce eligible deployment. It skips these periods when learning. A driver still running after the leader finishes retains control until their own finish.

In the log, `ai_intent` also reports player Race tactics. `mfd_index` remains the player's selection and `strategy` is the planner currently running. A gap of -1 means there was no eligible nearby rival on that side.

## Circuit learning and storage

With **Learn observed lap energy** enabled, two independent passes can confirm a full-throttle section and its end, even across separate cars. A flashback removes superseded sections and laps for that car. Earlier observations survive. A successful save logs `saved geometry` at session end. Swofty stores these small `ers-road-*.dat` files in the addon folder. If storage is unavailable, the current map stays in memory. Only section votes and observed speeds are shared. Energy history and power response stay private to each car.

The log distinguishes unavailable storage, missing or unreadable files, unsupported schema, invalid data and failed writes. Rejected geometry is relearned. The SDK can return the same error for missing and unreadable files.

## Power response after Overtake

After Overtake ends, the controller immediately considers the electrical power still being delivered. It starts with 1.5 seconds of protection (at least 2 seconds immediately after high-power Overtake), extending to 2.5 seconds if output persists after a verified zero setting. Native Overtake retains control while selected. The game can continue deploying or harvesting even when the gear setting changes. SOC targets are planning goals.

For a Spa check, compare `run_s` (geometric acceleration time), `lag_s` (reserve protection), `residual_s` (delivery after a zero setting) and `blocked_s` (recovery under a near-full setting). `shared_run` paces an acceleration zone. `response_cap` trims demand and `residual_cut` holds a zero request until charge recovers or the driver lifts. Keep the original trace for comparison and record any manual Overtake use.

## Reading the learning diagnostics

- Compare `run_s` with `effective_s` for the predicted remaining delivery window. Zero means no learned forecast. `elapsed_s` and `neutral_s` track the current acceleration and neutral intervals. `usable_j` caps present energy above the protected target by the measured deployment allowance. `tactical_target_pct` is the soft goal.
- `expected_full_w` estimates full-setting response after at least three paired observations. `response_samples` counts retained observations in the current band, `weak_cells` counts repeated neutral sections and `pacing_factor` gives the timing multiplier. Compare `prior_nominal_w` with measured `deploy_w`. A missing prediction appears as `nan`.

- Each car learns individual sections between two observed boundaries. `coverage_pct` shows the share of 128 sections with at least three passes by this car across modes. `ready_cells` is the count. A driver can reach full coverage even when pits or flashbacks interrupted every lap.
- Geometry helps estimate acceleration time. The separate section power and net-energy predictions run in observation mode. `power_error_w` and `net_error_j` report the measured value minus the previous mean on completion of a section with at least three earlier matching passes. A positive net error means the car spent more battery than predicted. `section_finish_j` estimates the charge at the line only when every remaining section has enough observations for this native mode and control state. Unknown values appear as `nan`.
- Stock and controlled samples stay separate. Mixed native modes contribute geometry only to the section model. The original whole-lap planner still requires complete laps. A flashback removes each affected car’s later votes and forecasts. An interruption discards the in-progress interval. A confirmed change of driver starts a fresh private history. Optional driver metadata can disappear without resetting the SOC target.
- Check `[adaptive-ers-reset]` and `[adaptive-ers-rollback]` for interruptions and rewinds. The trace includes steering, an interruption counter (`epoch`), assist state and remaining allowances (`deploy_left_j`, `harvest_left_j`) when readable. The new cache schema ignores older midpoint maps.

## How the profile develops

- Set minimum SOC, maximum SOC and race finish SOC in Addon Settings. Defaults are 5%, 80% and 25%. Existing profiles can retain earlier values. The planner clamps the finish target to the band. The first-lap estimate uses battery charge and driver inputs on every supported circuit.
- The learner records 16 net-energy sections and 128 distance cells per car and native ERS mode. After one complete lap with a majority native mode, provisional geometry gives an estimate of distance and time to the end of the straight. Energy forecasts still require three qualifying laps. A straight crossing the timing line is budgeted to the line and replanned on the next lap.
- After three valid laps between four observed timing-line crossings in the same native mode, look for `plan_source=weighted_lap` in the status log. Each car learns independently. Mixed-mode laps with a majority mode by distance contribute geometry and pedal demand to that mode. They cannot enter the stock energy forecast. See `road_laps` and `calibration` in the energy log. Controlled laps can inform the driving profile.
- The planner gives a straight a weight tapering from 1.25 to 0.75, other full-throttle sections 0.42 and partial throttle 0.22. It credits 80% of the average battery gain under braking still ahead. On a high-charge straight the planner anticipates nearby braking recovery and increases the request to make room. Qualify starts doing this at a lower charge than Race. Present charge limits spending even when future recovery is predicted.
- Until the profile has usable straight and corner data, the previous charge and distance logic remains available. Three unadjusted laps also establish a stock net-energy forecast for that fallback.
- Tapering can begin when the available energy would run out before the budgeted straight ends. No fixed Bahrain corner or distance triggers clipping. Charge and timing-line targets depend on available native recovery and the driver's choices.

## What the addon changes

The controller uses Swofty's reversible current-gear layers. Reductions scale a positive Medium or Hotlap setting in 5% steps. At 95% throttle or more on an eligible straight, the speed factor for the minimum deployment fraction rises from zero at 180 km/h to full at 198 km/h. It stays at full above that speed. It scales with available energy and the planner request. The controller uses the higher of this minimum and the scaled native setting. It can now assist partial requests, including above 330 km/h. Charge skips assist and uses only its upper target. Negative gear settings require a sustained harvesting event in that same gear and native mode before assist can raise them. The layer stays eligible while accelerating even if harvesting stops, and releases when the assist conditions end.

The setting is a fraction before the game's track factor. A zero track factor can still prevent deployment. The controller does not call the experimental AI mode selector or simulate button presses. The game supplies the braking recovery, electrical power limits and per-lap allowances. Native Overtake (raw mode 2), None and unrecognised modes receive no layer.

Braking, lifting below half throttle, entering the pits, a red flag, a local yellow outside a confirmed safety car or VSC, pausing, ending the session or losing valid telemetry releases the adjustment. The controller checks the car handle, role, field identity and immediate readback. Release failures are retried before reusing a layer. Core layers follow vehicle slots across rebuilds, so the addon also watches car rebuild/reset events. Swofty exposes no independent 2026 Boost activation signal. Its interaction with a Medium or Hotlap gear cell and the effect on actual AI pace still need an offline game run.

**Enable adaptive ERS and telemetry** is the master switch. Turn off **Apply ERS strategies** to record stock laps and compare the strategy estimates. **Include AI drivers** controls opponents independently. A missing MFD row leaves the player on native deployment. Missing car operations or an unavailable session, pause or resume subscription limit the addon to observation. With control on, the addon checks all racer identities even if AI control is off. An incomplete racer count, a conflicting player ID or a detected human opponent blocks adjustments. These checks cannot prove a session is offline. Keep online play out of scope.

In `swofty/loader.log`, per-car records include the strategy, finish target, requested scale, layer status and confirmed applied scale. `active` means the core returned the requested gear value. `cleanup_pending` means restoration is still being checked and the displayed scale is unknown. The energy and map records show observed net joules and projected section-end SOC. The optional field probe reports native capability and per-lap limits.

## Capture a clipping or AI pace comparison

1. In an offline session, enable **Record controller-rate ERS trace**. Leave **Trace vehicle ID** at **-1** for your car. For an opponent, enable **Include AI drivers** and select the vehicle's `car` ID from the normal status log. An ID identifies a vehicle slot within that session.
2. For a stock run, turn off **Apply ERS strategies** before starting the capture. For the comparison, repeat with it on, matching circuit, setup, fuel, tyres, weather, AI difficulty and native ERS mode. On Bahrain, compare the same lap distance from the final corner to Turn 1. Record when you press Boost separately.
3. Filter `swofty/loader.log` for `[adaptive-ers-trace]`. Each accepted poll for the selected car writes one row, nominally 10 Hz. Capture stops at 144,000 rows (four hours at 10 Hz). For another capture, leave the toggle off for at least one controller poll with observation enabled, wait for `ready to re-arm` after a recorded run, then turn it on again. Check for `trace started` on the first accepted sample.

Align runs by lap and `dist_m`. The snapshot records actual deployment and recovery **before** the controller processes that sample. `prior_scale` is the addon's last known scale for the slot on entry to the decision. `requested_scale` is the planner's estimate, including in stock runs. `layer` and `applied_scale` describe the result for subsequent physics updates. A `cleanup_pending` scale or unavailable request is reported as NaN. `budget`, `corner_adjusted` and `reserve_limited` explain how the planner chose the request. Check `prior_floor` and `applied_floor` alongside the scale. A scale of 1 can accompany a raised gear setting. A floor of zero means no confirmed minimum. Check the layer status for failed or pending writes. Paused, stale or rejected snapshots produce gaps. Use `seq`, monotonic wall time `t_s`, session generation and participant ID to spot discontinuities.

To investigate the Silverstone power plateau, check `target_soc_pct`, `planner_w`, `base_cell` and `applied_cell`. The last two fields are available on verified active layers. The comparison CSV calculates nominal power as `applied_cell × max_w` from the previous sample and pairs it with the next measured deployment. A fraction of 0.8 at 350 kW gives 280 kW nominal. A low delivered fraction can reflect track factors, game limits or timing. The SDK exposes no separate instantaneous track factor. Use the optional field probe to check the car's deployment allowance.

### Investigate a plateau before braking

Keep the original log. From the repository root with Python 3.9 or newer, run

```sh
python tools/summary.py loader.log summary.csv
```

Open the CSV and filter for `kind=straight`. Find the section by lap and distance. At Monza the timing line divides the main straight into two records. Inspect both, including the one ending at T1 braking. Use `cut_t_s`, `cut_seq`, speed and lap distance to align a recording. Mark Boost presses separately. The log clock starts at the first accepted trace row.

- Compare `entry_soc_pct`, `cut_soc_pct` and `braking_soc_pct`. The cut is the first observed transition below 1 kW of deployment while still on the straight. A missing cut or brake observation leaves the field blank.
- On straight rows compare `forecast_cut_s` and `forecast_usable_kj` with `neutral_start_s`, `neutral_start_m` and `useful_delivery_kj`. Times use the trace clock. The first sustained neutral period lasts at least 0.5 s. It may include a deliberate hold, so check the outcome before attributing it to clipping. Older logs leave unsupported predictions blank.
- Check `neutral_s` and `neutral_m`. Both measured deployment and MGU-K recovery were below 1 kW. A steady HUD percentage alone cannot establish this.
- Inspect `first_block_m`, `first_block_kmh`, `first_block_soc_pct`, `first_block_nominal_kw`, `first_block_deploy_kw`, `first_block_harvest_kw` and `first_block_left_j` together. These describe the first sustained shortfall with a verified command. The three durations `neutral_under_request_s`, `recovery_under_request_s` and `allowance_unknown_s` start once the half-second threshold is reached. An empty field means there was no supported observation.
- Compare `reserve_hold_s` with `blocked_deployment_s`. A hold follows a verified zero command for reserve protection. Blocked delivery requires a positive verified nominal command of at least 10 kW and less than 1 kW delivered for at least 0.5 s, even with zero recovery. The initial waiting period counts as low delivery. A confirmed exhausted deployment allowance has its own outcome.
- Inspect `harvest_kj`, `braking_harvest_kj` and `full_throttle_harvest_kj` on the lap row. A `superclipping_candidate` flags sustained full-throttle recovery alongside speed loss. Check footage for gradient, traffic and other causes.
- Each lap row covers uninterrupted observed intervals only. Gaps, flashbacks and lap boundaries split the report. Energy is an estimate using interval-start power and the following controller step. Older traces use elapsed log time. Missing command evidence stays unknown.

The addon logs changes to its own MFD selection under `[adaptive-ers-mfd]`. The trace records `mfd_index` for the player and `raw_mode` separately for the game. See [Swofty telemetry capabilities](docs/telemetry-capabilities.md) and the [full-grid benchmark](docs/benchmark.md).

### Inspect one capture

```sh
python tools/response.py loader.log response.csv
```

Compare `prior_pre_feedback_w`, `prior_planner_kw` and `prior_nominal_kw` with `deploy_kw`. Convert watts to kW before comparing. An unchanged native layer can have no confirmed command. The CSV links each verified command to the next measurement in the same gear and native mode. It includes the change in measured kW per second, time since the last observed Overtake sample, and time under a confirmed zero setting. Recovery and residual counts describe samples, so consecutive rows can describe one event. A missing gear setting stays unknown. Inspect repeated attempts separately using the source row numbers.

For validation, collect matched offline runs with strategies off, strategies on with straight assist off, and both on. Use the same setup, native mode, weather, fuel and tyres. Compare at similar SOC, speed and distance. Repeat with a selected AI car. Check the end of Spa’s lap for recovery and the exit from La Source for residual output. Mark manual Boost use separately.

### Compare two captures

A single weekend log can contain several captures. List them first and select the stock and active recordings separately. For example, if the list shows a stock race in capture 2 and a controlled race in capture 4, use

```sh
python tools/compare_traces.py loader.log --list
python tools/compare_traces.py loader.log loader.log --lap 4 --session 15 --stock-capture 2 --active-capture 4 --csv comparison.csv
```

You can also filter by `--stock-gen` and `--active-gen`. The tool rejects overlapping recordings and different session types. For separate files, use the same circuit, driver, car slot, session type and battery capacity for both runs. With Python 3.9 or newer, run the following from the source checkout. Use the lap numbers shown in the logs.

```sh
python tools/compare_traces.py stock.log active.log --lap 4 --active-lap 5 --csv comparison.csv
```

Omit `--active-lap` for the same lap number. Omit `--csv` for a console summary only. The CSV path must be new. The tool reads 0.7.1 and later compatible traces and compares each eligible active sample to the nearest eligible stock sample within 10 m, matching forward gear and native Medium or Hotlap. It requires two consecutive samples with at least 90% throttle, at most 2% brake and a gap of at most 0.25 s. It skips shifts and mode changes, and rejects mixed sessions, rewinds and unconfirmed layer states. For a straight crossing the timing line, run the example again with laps 5 and 6 to cover the second part. A zero-match error reports how many intervals passed each filter.

The speed difference is active minus stock. `prior_scale` and `prior_budget` refer to the preceding decision. `geometry_floor` means that present charge gave the straight a larger share than the stock forecast. The trace adds the control gate, budget in joules, horizon in seconds and the game's cumulative energy counters where available. A negative power reading releases the adjustment. The summary cannot establish causation or lap-time parity. Check fuel, traffic, tyres, Boost and corner exit speed.

## Build and test

See the [specification and roadmap](docs/SPECIFICATION.md) for acceptance criteria and the difference between simulated and in-game evidence.

Use CMake and a C++20 compiler to run the portable tests. CMake includes the log comparison tests when it finds Python 3.9 or newer. Providing `SWOFTY_SDK_INCLUDE` also builds the gear-layer tests. On Windows use ClangCL with the SDK to build the DLL and the registered addon callback tests.

```sh
cmake -S . -B build -DSWOFTY_SDK_INCLUDE=/path/to/sdk/include
cmake --build build --config Release
ctest --test-dir build -C Release --output-on-failure
```

The portable kinetic-energy and authority models remain available in the regression suite. [Swofty car physics](https://launcher.swofty.net/std/systems/car-physics.html)

Check `[adaptive-ers-recovery]` for a full second of continuous high-throttle recovery with a positive gear floor on the preceding poll. This event does not establish that the floor was active for the whole second.
