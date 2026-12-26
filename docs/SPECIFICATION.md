# Adaptive ERS 2026 — consolidated implementation specification

| Document control | Value |
|---|---|
| Revision | 3.2 |
| Updated | 26 December 2026 |
| Project | F125-ERS-Deployement (standalone F1 25 Swofty addon) |
| Development preview | v0.17.0 preview |
| Main baseline | v0.16.0 preview |
| Status | Active deployment preview; compiled and mock-tested, not validated in live gameplay |
| Scope | Windows only, offline single-player 2026 ERS cars; player and AI |
| Supersedes | Original Revision 1.0 design and subsequent v0.1–0.6 interim plans; historical docs remain research notes |

**Reading convention:** IMPLEMENTED = present in baseline source; CI VERIFIED = compiled/tested by GitHub Actions with portable or fake SDK fixtures, not a live game; REQUIRED = intended behaviour / acceptance condition not yet proven; PROPOSED = design recommendation for future work. Revision 2.3 adds the weighted planner. Historical CI evidence refers to the named baseline.

### 0.17.0 Telemetry and driver identification

Use [the 1.13.54 feed](telemetry-capabilities.md) for optional diagnostics only. Observe changes in known flags for a unique participant. Clear state across gaps, driver changes, rebuilds, pauses and session transitions. Keep player and AI samples separate. Retain previous deployment decisions and native Overtake behaviour. Report sustained non-delivery by remaining allowance and measured recovery. A missing allowance stays unknown.

The Windows package uses SDK 1.13.54. CI also compiles against 1.10.93. The 64-bit rebuild mask and deployment slots follow the live vehicle bound. The packet feed remains limited to 24. The 0.17 changes supersede older SDK and test limits below.

### 0.16.0 Delivery windows and Race tactics

This revision takes precedence over the historical descriptions below. See the [default tactics and validation procedure](../README.md#race-tactics-for-the-player-and-ai). No live performance improvement is assumed.

- Treat a verified previous setting worth at least 10 kW as evidence only with matching driver, mode, strategy and stable gear. Require forward progress, at least 95% throttle, no more than 2% brake, more than three percentage points above the protected goal and over half a second of known deployment allowance. Index response by gear, 20 km/h speed band and elapsed acceleration time. Keep up to 2,048 intervals and three laps per car. Remove intervals after a rewind and retain earlier evidence. Shared geometry contains no power measurements.
- Require at least 0.25 s of meaningful power and at least 0.5 s of neutral flow for a cut. Compare elapsed time and upcoming sections against the previous two laps on this straight. Renewed delivery supersedes a prior cut. Separate active recovery and neutral forecasts and take the shorter horizon without stacking the discounts.
- Bias early positive delivery on eligible long runs by up to 10% in Race, 20% when pressing or 25% in Qualify. One pass can raise the timing multiplier to 1.30, two matching passes to 1.75 in Race or 2.25 in Qualify. Speed bands interpolate soft requests with current charge. Timing and energy limits still apply. An unknown allowance disables the extra exit bias. A verified exhausted allowance withholds further Race or Qualify requests. Neither the power limit nor braking recovery is written.
- Player Race and included AI use per-car tactical decisions. Require valid adjacent gaps, a plausible physical separation and known lap totals for end-of-race decisions. Preparation and recovery adjust a soft target. A battle or the last two laps can release part of the base target while retaining the minimum. The last lap runs the Qualify planner. Charge takes priority when depleted.
- In race sessions, a confirmed safety car or VSC permits only Charge reductions for Race and included AI. Suppress all learning until the restart. Other cautions and red flags restore stock behaviour. Retain native Overtake, pit, identity, lifecycle and unsupported-mode guards.
- Validate on a matched offline stint. Compare timing and deployment at fixed distances, end charge, and measured neutral time. A higher setting alone does not demonstrate a pace improvement.

### 0.15.0 Measured delivery

This section takes precedence over earlier behaviour. Retain global safety, pause and session-end cleanup. After the leader takes the flag, a running car remains eligible until its own result changes. For qualifying only, a physically plausible wrap with an unchanged counter advances an internal lap ordinal. Raw telemetry keeps the game lap. A discontinuity still interrupts learning.

The per-car session model takes stable intervals within mixed laps without treating the entire lap as stock. Separate Medium and Hotlap, gear and 20 km/h bands. Require verified prior fraction at least 0.95, forward motion, straight inputs at 95% throttle or more, surplus over ten percentage points, known deployment allowance greater than half a second at maximum and no override. Estimate the full-setting fraction from measured power divided by previous nominal power, capped at one. Publish after three observations. After 32 samples use a rolling update with weight 1/32. The model resets on rewind, rebuild, identity, configuration or session changes. A pause breaks attribution.

At less than 1 kW for 0.5 seconds, count at most one vote per section per lap. Two consecutive laps in the same native mode confirm a weak section. Ignore stale votes and retract a vote on renewed strong delivery. On that straight only, discount half of future weak-section time in the pacing calculation, bounded to a factor of 1.15. Require observed power at least 25% and estimated power at least 35% of maximum, positive trajectory surplus and a known endpoint. Preserve all pending-power and reserve protections. No electrical limit, native mode or harvest writes. No claim of game-side power authority.

### 0.14.0 Electrical diagnostics

The selected trace vehicle gets a read-only observer. It never feeds strategy, learning, layer application or the existing recovery-based refusal detector. The current sample records deployment and MGU-K recovery as independent signals. Each becomes active at 1 kW. Flow is NEUTRAL, DEPLOYING, HARVESTING, MIXED or UNKNOWN. Negative or missing power cannot establish neutral flow.

The previous verified active gear fraction multiplied by its maximum power gives `prior_nominal_w`. A stable comparison needs the same strategy, forward gear and Medium or Hotlap mode at both samples, at least 90% throttle, at most 2% brake and a positive step up to 250 ms. Reset attribution across car, epoch, lap, assist or trace changes. Unverified commands stay unknown. A native layer without readback cannot establish a blocked command.

- Zero nominal power gives RESERVE_HOLD when the previous zero protected the target, ZERO_REQUEST otherwise, or RESIDUAL_DEPLOYMENT if at least 1 kW is still delivered.
- With positive nominal power and less than 1 kW delivered, exhausted deployment allowance gives LIMIT_REACHED. With at least 10 kW nominal, LOW_DELIVERY becomes BLOCKED_DEPLOYMENT after 0.5 s. This classification also works with zero harvesting. It cannot identify the underlying game mechanism.
- Other responses below half nominal give PARTIAL_DELIVERY. Remaining deliveries of at least 1 kW give DELIVERING. Otherwise outcome is UNKNOWN.
- `limit` identifies which measured lap allowances have reached zero. `hold` records current verified reserve protection. `pre_feedback_w` comes before response feedback and `planner_w` after it. These are estimates before layer rounding. MFD indices are 0 Charge, 1 Race, 2 Qualify, -1 unavailable or AI and -2 invalid.
- Summary straights require at least 90% throttle, no more than 2% brake and absolute steering up to 0.10. A possible superclipping event requires at least 0.5 s in one forward gear and native mode at 95% throttle or higher, at least 10 kW recovery, under 1 kW deployment and a speed drop of at least 2 km/h from the start of recovery. This is a review threshold, with no automatic intervention.
- The [benchmark](benchmark.md) covers synthetic CPU and memory use. Live performance, independent Boost input and the original Monza event remain unverified. See [SDK capabilities](telemetry-capabilities.md).

### 0.13.1 Maintenance

The deployment algorithm and defaults remain unchanged. The comparison tool selects the nearest stable stock endpoint within 10 m after filtering by gear and native mode. Equal distances favour the earlier endpoint. Capture starts and resets are logged once per transition. Invalid and incompatible geometry is rejected without migration. The manifest drives the release workflow and the [changelog](../CHANGELOG.md) supplies release notes.

### 0.13.0 AI race and sprint deployment

The AI rules in section 4 supersede the earlier race target for non-player drivers. Native ERS selection, actual recovery, player strategy and the response caps remain unchanged. Compare the AI log fields `ai_intent`, `ahead_ms`, `behind_ms` and `recent_gain_pct` against actual battery change and delivered power. The gap fields cover validated nearby pairs only. Missing gaps read -1 and an unavailable two-lap trend contributes zero.

### 0.12.0 measured response and circuit learning

This revision takes precedence over earlier controller descriptions. In 128 distance cells, accept a vote only after both boundaries and the entire interval have been observed with consecutive valid samples no more than 0.25 s and 1.5% of the lap apart. All samples require at least 90% throttle and at most 2% brake to vote for acceleration. Count each vehicle slot once per lap per cell. Require two observations and a two-thirds majority. An unknown endpoint disables shared pacing. Timing line crossings terminate the horizon. Per-track cache keys include a hash of the name and length rounded to a decimetre.

Keep reversible, per-car journals of up to 16,384 completed sections and 128 completed laps. Discard partial intervals on gaps. Rewinds remove passes ending beyond the restored position and remove whole laps from the restored lap onwards. Recompute whole-lap statistics from retained laps. A verified identity or capacity change clears that car’s personal estimates. Unavailable optional driver details retain the previous identity until conflicting evidence arrives. Always release layers on lost required data.

Separate Medium and Hotlap section forecasts by control state. Use interpolated battery change and time-weighted nonnegative deployment, including zero output. A mixed-mode cell can contribute geometry only. Score each new traversal against at least three previous matching visits before incorporating it. The section forecasts are diagnostic. Whole-lap priority calibration includes measured zero deployment under native full throttle and excludes controlled intervals.

On full throttle, estimate seconds to the next lift with current and observed cell speeds. Pace available energy over that interval. Only consecutive valid gear and mode samples inform response. Positive measured delivery can relax this extra cap within the original planner limit. Half a second of recovery at a verified setting of at least 0.95, with sufficient charge, halves that future cell's weight for the affected car and native mode. Delivery above 50 kW clears the mark. This redistributes opportunity when the game limits deployment. It cannot force the game to deploy.

Protect current power times the response allowance plus one poll. Start at 1.5 seconds (at least 2 seconds during high-power return from Overtake), increasing up to 2.5 seconds with observed residual delivery. An exhausted margin holds the request at zero while acceleration continues until output falls and charge recovers. Release on native overrides and invalid samples. Charge remains independent. The live settings for manual shadow estimates have been removed.

### 0.11.0 deployment and charge feedback

This section supersedes earlier planning examples. Race aims for 25%, Qualify 5% and Charge 80% by default. Each vehicle interpolates from its initial SOC (at least the finish target) to the target over the remaining lap. Re-anchor on lap, mode, finish setting or capacity changes. At 90% throttle and above with at most 2% brake, ignore errors within two SOC points and ramp in feedback through five points. A ten-point surplus increases demand by 15% and a ten-point deficit reduces it by 20%. Between 20 and 30 points of surplus, interpolate to full demand.

Qualify increases full-throttle corner demand by 15% and uses remaining energy divided by estimated time to the line as a lower bound before feedback. Both strategies cap straight demand by available energy divided by time to the straight end or timing line. Keep the one-step reserve cap. Charge bypasses forecasting and continues to rely on native recovery.

On eligible straights at 95% throttle, the floor ramps in from 50 to 55 m/s and scales down with less than a second of surplus. Race multiplies the request by min(1, 0.55 + 0.15 × seconds of surplus). Qualify uses the full request. Round scale and floor down in 5% steps, with a one-point deadband on adjacent upward steps below full scale. Use SET only where the floor beats the scaled gear value. Verify readback and reuse equivalent layers. Retain negative-cell recovery confirmation, native Overtake and lifecycle cleanup.

Detect a full-throttle recovery episode once per continuous 0.5 seconds or longer on a straight from 50 m/s, throttle at least 95%, deployment in [0, 1) kW and MGU-K recovery at least 10 kW. Compare the previous floor with measured power. This is a symptom to investigate, not proof of a malfunction.

Validate with matched runs in Barcelona. Record stock, reductions only and assist enabled separately. Use the same fuel, tyres, setup and AI difficulty, disable unrelated physics addons and record manual Boost use. Compare speed and stored energy at the timing line, 545 m and braking, plus deployed and recovered joules over the whole lap. Repeat with Trace vehicle ID set to an active opponent. Confirm pauses restore settings and Overtake remains native. A higher gear fraction alone cannot establish a pace improvement.

### 0.8.0 weighted planner

Race and Qualify use priority.hpp when a car has three valid laps in the current native mode, a mix of straight and non-straight cells and positive remaining demand. Otherwise the previous strategy below applies. Charge retains the upper target. Player and AI use separate histories.

The learner splits intervals at cell boundaries and the timing line. Each of 128 cells accumulates throttle-weighted time at or above 50% throttle with brake at or below 2%. At 90% throttle or more, straight runs confirmed on at least two thirds of laps taper linearly from 1.25 to 0.75 at cell centres. Other full-throttle cells receive 0.42 and partial throttle receives 0.22. A newly detected straight outside the learned run uses 1.0. Runs end at the timing line.

Remaining demand equals mean weighted seconds ahead times maximum native power times the observed ratio of positive unadjusted full-throttle energy to throttle-weighted maximum energy. Clamp the ratio to 10–100% and use 60% until measured. Credit 80% of mean positive store changes under braking ahead. Interpolate both forecasts within the current cell.

Available joules equal current store minus finish reserve plus credit, floored at zero. Multiply by current weight and divide by remaining demand to obtain the request. Cap at unity and at the present surplus above the finish reserve divided by maximum native energy for this step. Future recovery cannot relax that cap. The game controls actual power and regeneration.

Check `plan_source=weighted_lap` and trace fields `priority`, `weighted_demand_j`, `recovery_credit_j` and `lap_budget_j`. Straight share is diagnostic only under this planner. Verify actual deployment and end charge in matched offline runs.

### 0.7.1 review

The review reproduced a high-charge zero request in a synthetic case. A 4 MJ battery starts at 90%, with a 30% Race target, four 400 m straight windows, 80 m/s speed and 350 kW reference power. The first net section includes recovery and the next 15 sections each consume 160 kJ. The stock projection reserves all 2.5 MJ of discretionary energy for those later sections. The earlier straight planner therefore requests zero even at 90%.

Race and Qualify now take the larger of the stock straight budget and the current straight's distance share of existing charge above the finish target. The first straight in this example receives 600 kJ over 5 s. That gives a 120 kW planning reference, a 34.29% request and a 30% gear-cell multiplier after rounding down. The game still determines actual watts. The trade-off is earlier spending and potentially less assist on later straights. This example does not establish the cause of the reported in-game slowdown.

The regression suite covers 300,000 seeded decisions and simulated callback runs of 22 cars for 70 laps and 32 and 64 cars for six laps at 900 samples per car per lap. These runs check stock separation, learning, per-car actuation, native-mode isolation and restoration. They use scripted driver inputs and battery values with a fake core. They cannot measure actual core overhead or AI lap times.

## 1. Objective and non-goals

Provide realistic, adaptive electrical deployment and recovery for the F1 25 2026 cars, with charge management that reacts to actual SOC, driver inputs, circuit geometry and remaining straight length, and keeps the AI competitive. The player should be able to choose Charge, Race or Qualify in the normal Car Settings MFD. AI must independently manage its own energy strategy rather than follow the player's selection. The system should learn on any supported circuit without requiring a hand-authored Bahrain map.

The earlier random superclipping and AI slowdown reports are motivation, not a reproduced root cause or a demonstrated fix. Unconditional position triggers, incorrect battery accounting, and interaction with baked AI performance data were hypotheses from the earlier discussion. The acceptance goal is to avoid unnecessary loss of deployment while managing real energy shortages; do not eliminate legitimate native clipping or manufacture extra battery energy.

Keep F125 Input Overlay separate. Reuse supported Swofty interfaces; do not patch guessed offsets, force global AI speed/grip/power multipliers, inject controller input, fabricate SOC, change native mode selection, or overwrite native ERS limits without a separately verified design. Do not combine with older competing ERS modifiers when obtaining a stock baseline. Offline single-player is the only supported test scope; online compatibility is not claimed.

## 2. Historical evidence and SDK compatibility

- dev v0.7.0 includes real calls to the Swofty named car-operations layer API, not merely shadow recommendations. Main v0.5.0 is older; do not describe dev as merged or released. At review, dev was four commits ahead and one behind main; closed PR #1 is historical. No GitHub Releases were listed.
- CI for the exact dev baseline succeeded on Windows (ClangCL DLL build, native callback fixture, gear-layer and portable tests) and Ubuntu (portable and SDK gear-layer tests). Windows preview artifact **Adaptive-ERS-2026-0.7.0-preview** exists. No real-game recording or live Steam/EA runtime result was provided for this review. Passing mocked readback is not proof of changed shaft power, pace, native boost or correct recovery.
- Manifest requires launcher >=1.10.86; the historical workflow pinned Swofty v1.10.93 commit 1062e39ebaa2e65cbfe8a47c0f8b0acadbbfd07d. Upstream latest at review: v1.10.99, published 2 December 2026 11:23:17 UTC. The API, live, MFD, cars and events headers were byte-identical between the pin and v1.10.99. No v1.10.99 DLL rebuild or gameplay test was performed; retain the reproducible pin until a dedicated compatibility run.
- SDK heading refers to ERS fields as v7 while the tagged table reports v5; the current design checks table >=2, actual named field resolution, expected field ID, per-car handle and readback rather than rejecting a working v5 table. Swofty field availability is still build dependent. MFD left/right support is documented for reference build and Steam 1.0.145; other builds can display a row without usable input.

## 3. Architecture and ownership

```text
Native game / Swofty live snapshot
         | SOC, inputs, raw mode, gear, lap distance, session/identity
         v
Session & per-car validity / timeline guard
         |                             |
         |                             +--> per-car learner (observed + stock)
         |                                  16 energy bins / 128 road cells
         v
Player MFD strategy OR AI state machine
         | setpoints / independent selection
         v
Strategy planner (SOC fallback / geometry / stock forecast)
         | requested scale 0..1
         v
Eligibility + 5% quantization --> DeploymentLayers (named positive gear cell)
         |                           | token, identity, readback, cleanup
         v                           v
Native power delivery and recovery --> observed telemetry / diagnostics
```

The game owns physical battery state, MGU-K delivery/recovery, power and per-lap allowances. The addon owns strategy selection, its learned data and reversible deployment scale layers only. Strategy is not native ERS mode. The portable kinetic reference model and original LeaseManager are useful regression models, not the live controller. No direct harvesting actuator, simulated battery write or native MFD replacement is present.

| Source | Responsibility at baseline |
|---|---|
| native/src/plugin.cpp | Swofty callbacks, MFD, session/identity, sampling, learning, planning, logging, lifecycle |
| strategy.hpp | strategy setpoints, AI hysteresis, SOC fallback, straight/corner budgeting |
| learner.hpp | distance interpolation, per-car/raw-mode statistics, stock separation, geometry |
| profile_map.hpp / straight_plan.hpp | section budgets, predicted SOC, straight extent and power horizon |
| deployment_layer.hpp | live named field resolution, gear-specific scale, readback and cleanup |
| capability_probe.hpp | optional read-only car-ops diagnostics |
| controller.hpp / profiles/track_profiles.txt | legacy manual-profile Medium shadow model; not active strategy authority |
| energy_flow.hpp | signed kinetic-energy simulation, efficiency and battery/lap constraints |
| authority.hpp | historical simulated lease protocol (10% cap, sticky global fault); **not** current runtime policy |

## 4. Player and AI strategy requirements

### Player
IMPLEMENTED: a separate addon row **ERS STRATEGY** in the existing Car Settings MFD, values CHARGE (0), RACE (1, default), QUALIFY (2). Normal MFD left/right selection. It is not a rename/replacement of the game's native ERS row. Applies on the next controller poll (nominally 0.1 s, not guaranteed latency); changes only the player car. Missing/invalid row, unavailable player identity, or AI takeover of the player car relinquishes deployment to the game. Native Overtake/raw 2 and None/raw 0 are untouched; independent 2026 Boost status is not exposed/proven.

### AI
Each opponent uses its own state. In qualifying, driver status selects Charge on out-laps and in-laps, Qualify on flying laps and native control when the phase is unavailable. In races and sprints the following rules apply in order.

1. Clamp the AI race target to the configured SOC band. At or below the minimum, charge until reaching the AI target. When that target equals the minimum or the car is on the final lap, resume five percentage points above the minimum, capped at the maximum.
2. When the total lap count is known and the zero-based car lap equals that count minus one, use the Qualify planner down to the minimum reserve.
3. For Attack or Defend require adjacent classified cars on track, a positive trailing gap up to 1000 ms, at most 160 m separation in race distance and at least ten SOC points above the AI target. Hold through 1300 ms and three points above target. Prefer the closer rival. Reject ambiguous positions, cars in the pits and invalid progress. A position identifies a neighbouring competitor only. All layers use vehicle IDs.
4. Push with 30 points above the AI target, reduced to 20 when the two most recent consecutive complete controlled laps averaged at least two points of battery gain per lap. Stop below 12 points above target. Reuse the per-car rewindable lap journal. This trend changes the entry threshold only.
5. Otherwise use Race. Push, Attack and Defend use the Race planner with a target halfway between the minimum and AI race target. Increase straight demand by 20% before trajectory and response limits. Release the gear layer during native Overtake. No AI action depends on the player's MFD.

The table below gives player defaults.

| Strategy | Default finish SOC | Intent |
|---|---:|---|
| Charge | 80% | Save energy; suppress eligible positive assist below upper target; spend only surplus above target. Native recovery, not forced charge. |
| Race | 25% | Sustainable electrical assist across lap; budget against reserve, straight length and learned recovery. |
| Qualify | 5% | Spend more on flying lap; protect minimum reserve, not race finish target. |

Required: retain native modes and user boost priority; no forced gear changes, excessive harvesting torque, or shared AI/player state. Verify exact 2026 native mode and boost semantics for target builds, including momentary override in Medium/Hotlap. Until proved, treat this as experimental and run stock comparisons first.

## 5. Settings and user controls

| Manifest ID | Default | Meaning |
|---|---:|---|
| observe | true | Master adaptive ERS + telemetry switch |
| apply_strategy | true | Enables live eligible deployment layer; off records stock relative to this addon |
| straight_assist | true | Experimental minimum deployment fraction on eligible straights |
| include_ai | true | Observe/control eligible AI independently |
| learn_laps | true | Per-car observed/stock learning |
| trace_enabled | false | Capture up to 144,000 accepted samples for one vehicle and Overtake changes for included drivers in loader.log. Toggle off for a poll and on to rearm. |
| trace_vehicle | -1 | Follow the player (-1) or select a vehicle slot (0–63). Opponent capture requires include_ai. |
| probe_ers_fields | false | Read-only capability diagnostics |
| reserve_percent | 5 | Minimum planned SOC (0–50, step 5) |
| max_soc_percent | 80 | Maximum planned SOC (55–100, step 5) |
| finish_soc_percent | 25 | Player Race finish target (0–100, step 5), clamped to band |
| ai_finish_soc_percent | 15 | AI Race finish target (0–100, step 5), clamped to band |

Required: explain that apply_strategy and include_ai are currently **on by default**; stock testing must explicitly disable apply_strategy and other ERS modifiers. The planner setpoints are not hardware cutoffs or regulatory limits. Upper target does not disable native recovery. A future safer preview default (opt-in active control) is recommended pending user approval and real-game evidence, not implemented by this documentation change.

## 6. Sampling, identity and lifecycle

IMPLEMENTED: nominal 10 Hz planner/sample (0.1 s), 1 Hz per-car status log. Up to 64 vehicle slots; use vehicle IDs, not UDP slots or classification position. Without tracing, player-only stock observation uses a single-car read when the player ID is valid. Active control with a car-operations table reads the grid to check the reported racers, even when AI control is off. Verify snapshot sequence before and after car collection; duplicate samples are ignored and stale >0.25 s invalidates state. Poll timing is not guaranteed in-game. Required have bits for session and car must be present; session type 5–14 treated as qualifying and 15–17 as race/sprint by current code; HUD visible, no safety car, red/yellow or chequered flag; finite track length, 2026 ERS class (1), racer, active result status, not in pits, speed >10 m/s. Verify session enum mappings on target builds. The mandatory pit state is supplemented by the available pit-lane status, limiter, pit timer and local yellow flag. Missing advertised detail or a mismatched detail vehicle rejects the car. The SDK can omit optional signals. Explicit Time Trial, hidden HUD reasons and an empty track key reject the session.

Identity combines session generation, session type, track key/length, vehicle slot, participant, player/AI role and available team, driver and race number. The layer also checks the native handle. The SDK may report an unknown participant and no extra identity. Same-role slot reuse can then be indistinguishable without a rebuild event. Reset state on changed track/session, slot reuse, invalid sample, rewind, invalid sequence or relevant capacity change. Session start/end/unload, pause/resume and car built/reset events are registered; rebuild events mark a bit for cleanup at next frame. Ended generation is rejected. Clean up on disable, loss of eligibility, gear/mode changes and unavailable core. Failure to subscribe to any basic session or pause/resume callback disables adjustments. Missing typed car rebuild events are logged. Pausing, deactivating or clearing stale state cannot make a previously seen sequence fresh. An unavailable handle during removal leaves cleanup pending until a different handle or updated cell can be verified.

The grid check requires a local player, matching racer count and matching vehicle and player IDs. All opponents must report AI control. A second human racer blocks adjustments. A grid made up of AI opponents cannot prove a session is offline. Swofty offline play is the supported scope. Keep the grid checks in place. Verify that addon disable/unload restores native state even when no subsequent frame runs; prove slot reuse and reset ordering with real core. Do not treat cleanup_pending as restored; a failed restore must block reapplication for that slot until confirmed. Decide whether to escalate to global lockout; current live backend is per-slot, unlike the historical portable authority model.

## 7. Automatic profile and energy model

Use joules and watts internally, m/s and metres, normalized lap progress x=d/L, SOC=E/C. Positive net section energy drains battery, negative recovers. Read actual SOC and capacity from the game; never integrate an artificial battery over the native value.

### Learning (IMPLEMENTED)
- Per vehicle and raw native mode 0..3, maintain 16 energy sections and 128 road cells, bounded to 1,000 accepted laps per statistics bucket. Use linear interpolation across boundaries and observed battery change, running mean/sample standard deviation, and straight votes. Finite signed deployment readings remain eligible for learning. A negative reading releases the active layer. An exact track-length sample belongs in the last cell until the lap counter increments. A near-zero crossing distance still completes a lap. Complete laps only, from one observed timing-line crossing to the next; reject mixed native modes, significant distance/time gaps, rewinds and battery capacity changes.
- Separate all observed laps (including controlled geometry) from stock-only energy baselines. A lap touched by a layer is excluded from stock; a straddling interval marks both laps. Require three complete accepted laps for a forecast. Straight cell known if at least two thirds of laps vote straight; instantaneous straight is steering magnitude <=0.10, throttle >=0.90, brake <=0.02. Require an observed endpoint; never assume the whole circuit is a straight.
- Per-car energy statistics are session-local. Only circuit votes and observed section speeds persist; logs can survive a reset. No guarantee that all laps are clean (traffic, weather, native boost or other mods may influence data). Standard deviation is diagnostic, not a confidence-weighted control bound. A stock baseline is relative to this addon's layers, not proof of completely unmodified game physics.
- The first lap works from current SOC and driver inputs, even when no profile is available. Geometry-only and stock-lap plans progressively replace fallback. Manual profiles remain optional, legacy shadow diagnostics; empty file is valid and active planning does not require it.

### Planner (IMPLEMENTED)
Let C be capacity, E current store, Smin/Smax planned SOC band, Sf strategy finish target. Validate finite inputs and valid ordered setpoints. At each step, power cap reference Pmax is the game-reported native maximum, not the already-scaled output. The step cap uses at least the nominal 0.1 s interval for a forward decision. Its calculation is
```text
spendable_j = max(0, E - C * reserve)
scale_step  = min(1, spendable_j / (dt * Pmax))
```
Charge uses reserve=Smax directly. Race/Qualify fallback uses target=min(1,(SOC-Sf)/((Smax-Sf)/2)) above Sf, otherwise zero (handle zero-width band). Non-straight target is multiplied by a SOC-dependent factor: base 0.50 Race or 0.75 Qualify, approaching 1 at upper band. The final target is limited by the step cap; no guaranteed realized SOC or motor power is implied.

For the fallback with stock statistics, estimate remaining signed energy section-by-section. Clamp planned consumption to available store above floor and planned recovery to room below the ceiling. If full planned positive consumption would finish below Sf, bisection (16 iterations) reduces the positive budget; return shortfall if even zero spending cannot reach Sf. Recovery is a forecast credit, not a command. Compute straight remaining metres and horizon t = remaining distance to the straight end or timing line / current speed; budget scheduled positive energy plus available forecast surplus, capped by energy above minimum; target power <= min(Pmax * band_fraction, budget/t). Allocate current energy above the finish target proportionally across remaining known straight metres. The distance share excludes future recovery and sets a lower bound on a Race or Qualify straight budget. If it exceeds the stock forecast, use the distance share and protect the finish target on this step. Both cases keep the SOC power cap. Charge still protects the upper target. Replan at timing line; a straight can cross it but the old lap budget cannot.

At 50% SOC on an unlearned straight with zero trajectory error and a nonbinding step cap, Race requests 90.9% before rounding and Qualify requests 100%. In a 4 MJ example, Race has 1 MJ above target, enough for an average 200 kW over five seconds. The game determines delivered power.

### Harvesting and regulation (partial)
Current live planner withholds positive assist to give native braking recovery a chance; it does not raise regenerative torque, set negative cells, write energy store, change efficiencies, change deploy/harvest limits, or enforce independent FIA 2026 energy allowances. The portable energy_step model separately tests signed drive/recovery, efficiency, battery headroom and per-lap battery budgets. Its parameter values are inputs, not proof of regulatory compliance. REQUIRED: version-pin official 2026 rules and confirm game model (including competition/session-specific allowances), units, MGU-K shaft vs battery energy, lap reset, native power curve and boost semantics before claiming realism or adding any recovery actuation. Do not use observed net SOC change as unbounded motor demand.

## 8. Deployment, clipping and native fallback

IMPLEMENTED: active adapter resolves **ers.medium.gear_1..8** or **ers.hotlap.gear_1..8** via Swofty field lookup and checks ID against the SDK constant; checks the car identity, handle and finite gear fraction before applying a reversible layer. Reduction scales are quantised in 5% steps. With straight assist enabled a minimum fraction can raise the setting above stock even when scale is 1. Raising a negative setting requires sustained recovery or continuation of the same eligible assist. None, Overtake and unknown modes stay native. Applies only when valid strategy, throttle >=0.5, brake <=0.02 and finite known steering. Release when not eligible. Restore on gear or role changes; retry cleanup after failed/deferred unlayer, retain token when possible and report unknown applied scale if restoration unconfirmed. Core layers may follow slot resets; callback cleanup and actual restoration need game verification.

A scale reduction is a strategy request and not necessarily observable clipping. Classify observed events:
1. Native limit / depletion: game output falls with native limits or actual low SOC.
2. Planned energy conservation: requested and confirmed reduction from the addon, justified by selected mode or future energy budget (may occur at high SOC in Charge or on a long straight).
3. Unexplained drop: no expected native or strategy reason, mismatched layer/readback, or interruption in a high-priority acceleration zone. Investigate against stock telemetry.
The current algorithm intentionally tapers during long straights and can lower corner assist; no fixed corner triggers intervention. It does not guarantee high-SOC Race/Qualify can never clip. REQUIRED: avoid unnecessary or abrupt taper, especially on acceleration/attack, preserve native boost and no unexplained high-SOC clipping. Add release hysteresis/rate limiting and explicit priority protection if measured transitions/pace require it. Any future custom map should let users mark deploy/harvest/protected sections by strategy without bypassing energy or safety constraints.

## 9. Diagnostics and future circuit editor

IMPLEMENTED: loader.log records car/role, lap and distance fraction, raw mode, store/capacity J, deploy/harvest W, max W, speed, throttle/brake, strategy/finish target, plan source (native/current_soc/straight_geometry/stock_laps), requested scale, layer status, applied scale, legacy shadow reason and forecast fields. Completed lap energy/map records include net_j, means, sample deviations, observed/predicted finish error where available, section targets and projected SOC; probe logs return codes and signed medium gear cell counts. active means scaled cell readback, not measured power. cleanup_pending means unknown scale/restore incomplete. Map diagnostic may use all observed laps; actual strategy forecast uses stock baseline.

IMPLEMENTED in Revision 2.1: opt-in controller-rate trace for a single vehicle (nominal 10 Hz, capped at 144,000 rows per capture). Rows include monotonic elapsed time, sequence, session and participant identity, lap distance, observed SOC, deployment and recovery, speed, gear availability, inputs, native and addon modes, planner budget source, corner/reserve modifiers, previous and newly confirmed scales, and layer state. Stock capture computes the selected car's advisory request each poll while actuation is disabled. Trace gaps mark unavailable samples. The planner explanation describes an addon request; attributing a measured power drop to that request requires time/distance-matched evidence. README documents capture and alignment. REQUIRED: measure in-game logging overhead and collect matched stock/active runs. No graphical circuit editor or user-drawn deployment zones exist yet.

Revision 2.2 adds the control gate, track key and length, driver ID when known, straight budget and horizon, and optional native cumulative deployment, recovery and recovery limit. The comparison script reads one 0.7.1 or 0.8.0 capture per run and matches stable full-throttle samples by lap distance, gear and raw mode. It associates observed output with the preceding decision. See the [comparison instructions](../README.md#compare-two-captures) for matching rules and limits.

PROPOSED editor: Swofty overlay/settings integration displaying circuit layout (verified coordinates), distance-aligned SOC and deployment/recovery graphs, current learned straights, predicted finish target, separate Charge/Race/Qualify profiles, draggable/snap-to-distance protected/deploy/harvest zones, override validation and reset to automatic. Track identity, length, versioned persistent profiles and import/export must not mix layouts or silently override native mode. Preview first; any actual harvest-zone write remains blocked pending verified actuator. Do not repurpose Input Overlay or add a conflicting hotkey without explicit approval.

## 10. Verification and acceptance matrix

CI baseline evidence: controller, learning, profile-map, strategy, energy-flow, portable authority, SDK deployment-layer tests, and Windows registered callback adapter tests; Windows and Ubuntu jobs succeeded at the pinned commit. The release job verifies the Windows DLL and manifest in both preview packages. Passing tests demonstrate arithmetic and fake-backend behaviour, not live performance.

| ID | Acceptance / evidence needed | Baseline status |
|---|---|---|
| A01 | Build Windows DLL, Linux portable, package manifest/DLL | CI VERIFIED |
| A02 | First-lap strategy differs with SOC and mode, no manual track config | CI VERIFIED synthetic |
| A03 | Independent player/AI selection and race hysteresis, qualifying phases | CI VERIFIED fake SDK |
| A04 | 16/128 learning, capacity and mode isolation, gap/rewind rejection, stock segregation | CI VERIFIED synthetic |
| A05 | Long/short straight budgeting, timing-line split, recovery saturation/finish shortfall | CI VERIFIED synthetic |
| A06 | Current-gear Medium/Hotlap only, guarded assist on negative cells, identity/readback and cleanup | CI VERIFIED fake SDK; live unproven |
| A07 | MFD row changes with actual controls, native ERS and Boost priority on target build | REQUIRED live test |
| A08 | All eligible 2026 cars deploy/recover as expected; no unexplained slowdown in stock-vs-addon comparison | REQUIRED live test |
| A09 | No unwanted clipping on high-SOC straight/exit; planned taper traceable to strategy | trace and comparison tool implemented. REQUIRED matched gameplay evidence |
| A10 | Native fallback on unsupported build, missing data, pause, pit, flag, flashback, reset, session transition, disable/unload | partial mock coverage; REQUIRED live test |
| A11 | Native Boost and override detection | Grid screening retained. REQUIRED independent Boost validation |
| A12 | Actual native harvesting, energy/power limits and applicable FIA rule conformance | REQUIRED; no independent live validation |
| A13 | Automatic profile usable across circuits, including layout without preloaded manual map | synthetic; REQUIRED multi-circuit live |
| A14 | Graphical editor, persisted custom maps and versioned settings | PROPOSED; not implemented |
| A15 | Stable performance with full grid across long races, bounded layer/log overhead | Mock endurance covered. REQUIRED in-game benchmark |
| A16 | Separate neutral flow, reserve protection and non-delivery with stable previous commands | Synthetic coverage. REQUIRED matched Monza runs |

Game validation sequence: install the current preview in a clean offline profile. Disable apply_strategy and old ERS mods; capture stock player and AI on a known circuit (Bahrain first) using matched difficulty, setup, fuel, tyres, weather and session. Obtain at least three complete constant-native-mode laps where possible, and comparable qualifying out/flying/in laps. Re-run with player strategies one at a time, then AI separately, then both. Compare lap/sector times, acceleration and speed by distance, actual SOC/energy harvested and deployed, native mode/boost, layer status and cleanup. Repeat same scenarios for high/low SOC, pit, safety car, flag, reset, flashback, pause, end/unload and role changes. Test long and short straights, different circuit and target Steam/EA builds. Do not define a universal acceptable pace delta without baseline variance and user-approved tolerance; set matched A/B acceptance bounds before approving a release. Record CPU/frame time, sample rate, logs and memory over long runs. Roll back/disable immediately if cleanup, boost or AI pace is incorrect.

## 11. Next work, in order

- **0.14.0 — Diagnostics.** Implemented trace classification, structured exports, MFD logging and synthetic full-grid benchmarking. Next collect matched footage and traces, verify live overhead, Boost timing and cleanup.
- **0.15.0 — Native control and AI parity.** Measure Medium and Hotlap response for player and AI, track factors, usable harvesting authority and whether straight assist suppresses useful recovery. Preserve Boost and Overtake. Assess supported interfaces before considering upstream changes.
- **0.16.0 — Calibration.** Compare deployment, neutral running and recovery using straight length, traffic, energy and expected braking. Validate qualifying, long races and player/AI parity. Any active recovery change requires demonstrated control authority.
- **0.17.0 — Predictive energy management.** Forecast braking recovery, next corner exit SOC and the value of energy in later acceleration zones. Compare against current targets using matched laps.
- **Later research.** Retain the proposed circuit editor and require independent evidence before changing native harvesting.

## 12. Version history and source trail

See the [changelog](../CHANGELOG.md) for v0.8.0 onwards.

- v0.1: standalone observation-only per-car predictor, conservative manual shadow zones.
- v0.2: automatic 16-bin learning, separate modes/cars, initial CI.
- v0.3: per-mode manual profiles, simulated lease and capability probe.
- v0.4: learned finish forecast, stale sampling fixes and Windows preview packaging.
- v0.5: automatic per-car energy/SOC maps and portable kinetic model; main baseline.
- v0.6: SOC band and learned straight-length planner.
- v0.7 added the Charge/Race/Qualify MFD, independent AI strategy and reversible gear layers.
- v0.7.1 adds the distance share for mixed energy sections, endpoint and signed-power learning fixes, grid and lifecycle checks, and a [trace comparison tool](../tools/compare_traces.py). The development preview remains unverified in game.

Evidence: project discussion on 30 November (original Adaptive ERS 2026 design and superclipping/AI investigation) and 1 December (SOC setpoints, straight lengths, MFD strategy and automation); source, manifest, README, workflow, tests and branch history at the exact baseline. Earlier chats were retrieved as summaries; not every original transcript/artifact was accessible. This repo document is the canonical consolidated revision rather than an edit to an old chat.

- [dev baseline](https://github.com/L0G4NN/F125-ERS-Deployement/tree/8d3ac76a62c5d78d23bfa7575eef63d57b1b7210)
- [main baseline](https://github.com/L0G4NN/F125-ERS-Deployement/tree/4d31121a0f8a32b5b1a7d063a35441b04a81d048)
- [CI run and preview artifact](https://github.com/L0G4NN/F125-ERS-Deployement/actions/runs/46686874500)
- [Swofty SDK pinned commit](https://github.com/Swofty-Developments/SwoftyLauncher/tree/1062e39ebaa2e65cbfe8a47c0f8b0acadbbfd07d/packages/sdk/include)
- [Latest upstream release at review](https://github.com/Swofty-Developments/SwoftyLauncher/releases/tag/v1.10.99)
- [MFD reference](https://launcher.swofty.net/reference/std/mfd.html) / [Car physics](https://launcher.swofty.net/std/systems/car-physics.html)
- [Historical actuator investigation](actuator-investigation.md) / [Historical authority prototype](authority-design.md)
