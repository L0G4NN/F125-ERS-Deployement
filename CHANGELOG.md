# Adaptive ERS 2026 release history

## 0.17.0

Windows x64 offline preview. Install one package. For Overtake diagnostics use Swofty 1.13.54, UDP 2026 and Record controller-rate ERS trace. Enable Include AI drivers to compare the field. Existing Race and Qualify settings still work.

- Record changes in each matched driver's Overtake availability and activation. Export player and AI events with `python tools/overtake.py loader.log events.csv`. A stale flag becomes unknown. This observation cannot identify a manual Boost press and never changes deployment.
- The straight and lap report records speed, charge, nominal and delivered power, recovery and remaining lap allowance at the first sustained delivery shortfall. It distinguishes neutral running, recovery and missing allowance evidence.
- Select repeated lap numbers across a weekend using `python tools/compare_traces.py loader.log --list` and the new capture or generation filters.
- Support up to 64 live vehicle IDs for controller state, deployment cleanup, rebuilds and trace selection. Packet 16 covers at most 24 participants. Test both 1.13.54 and 1.10.93 SDKs.
- Automated and simulated tests cover these changes. In-game performance and packet coverage still require an offline run.

## 0.16.0

Windows offline preview for Race and Qualify. Leave Apply ERS strategies, Learn observed lap energy and Straight-line assist enabled to test deployment timing.

- Use measured neutral intervals to spend energy earlier on the same straight. Keep separate response history for Medium, Hotlap, Race and Qualify. A flashback removes superseded evidence.
- Race now prepares for a nearby rival, attacks or defends, then recovers. The player and AI retain separate normal reserves. Account for recent lap energy balance and release reserves over the last two laps.
- Under a confirmed safety car or VSC, Race and included AI can withhold eligible deployment to conserve charge. Suspend learning until racing resumes.
- Compare predicted windows, measured sustained neutral intervals, available energy and tactical targets in the trace and straight summary.
- Native Boost, braking recovery and power limits remain under game control. Verify speed, energy and lap times in a matched offline run.

## 0.15.0

Windows offline preview. Install a single package. Keep a copy of the previous build for matched comparisons.

- Cars still running after the first chequered flag retain control until their own finish, subject to normal safety and session checks.
- Recognise a continuous qualifying start when lap distance wraps before the game increments the lap counter. Keep genuine rewind handling.
- Estimate delivered power separately by car, native mode, speed and gear. Repeated low delivery can move some demand earlier on the same straight. Existing reserve limits, harvesting and native Overtake stay in place.
- Trace the full-setting estimate, sample count, weak sections, pacing factor and calibrated energy sections. Car summaries now explain the actual gate or gear layer.
- No live pace gain has been verified. Test with **Record controller-rate ERS trace** enabled. See the README for comparisons.

## 0.14.0

Windows · Offline single-player · Install either the standalone .swoftyaddon or the equivalent ZIP in Swofty Launcher.

- Added optional trace diagnostics for neutral running, reserve holds, residual power and sustained non-delivery with or without recovery. Measured flow and previous command response appear separately.
- Logged MFD selection changes and added controller timing, power before feedback and remaining allowance status to trace rows.
- Added a Python summary tool for observed lap and straight segments, including SOC at deployment cut and braking, energy totals, neutral distance and possible superclipping. Response and comparison CSVs now expose command attribution.
- Added a reproducible full-grid benchmark and SDK capability review. Actual Monza behaviour and manual Boost still require matched gameplay and telemetry.
- Deployment, AI strategy, harvesting, the SDK pin and default settings remain unchanged. Enable **Record controller-rate ERS trace** for detailed analysis.

## 0.13.1

Windows · Offline single-player · Install either the standalone .swoftyaddon or the equivalent ZIP in Swofty Launcher.

- Fixed missed telemetry matches near shifts and mode changes. Comparisons now use the nearest stable stock sample within 10 m in the same gear and native mode. If no samples match, the tool reports how many passed each filter.
- Added trace start and reset messages and reasons for rejected geometry files. Existing geometry files remain compatible.
- Updated installation links, automated release version checks and added issue templates.
- Player and AI strategies, default targets, deployment and harvesting behaviour are unchanged from 0.13.0. Live power delivery and AI pace still need matched gameplay evidence.

## 0.13.0

Added independent AI race targets, surplus spending, attack and defence decisions and a final-lap push. Default AI and player Race targets are 15% and 25%.

## 0.12.0

Added measured response protection after Overtake, shared acceleration sections, geometry caching, flashback handling and residual power diagnostics. Removed shadow mode.

## 0.11.0

Introduced proportional straight assistance, per-car charge targets and requested versus delivered power diagnostics.

## 0.10.0

Revised Race assistance and tapering, added provisional geometry after one complete lap and extended optional trace capture to 144,000 samples.

## 0.9.0

Added experimental straight assistance, Overtake-aware learning, pause handling and harvesting diagnostics.

## 0.8.0

Introduced a shared corner and straight energy budget, revised recovery learning and gear restoration.

Earlier milestones are in the [specification](docs/SPECIFICATION.md#12-version-history-and-source-trail).
