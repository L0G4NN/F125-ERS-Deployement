# Full-grid planner benchmark

Run the standalone benchmark from the repository root. It requires a C++20 compiler. The Swofty SDK and the game are unnecessary. These commands target the test harness only. The game addon remains Windows only.

```sh
g++ -O2 -DNDEBUG -std=c++20 -Wall -Wextra -Wpedantic -I native/src tools/benchmark.cpp -o benchmark
./benchmark 22 70
```

From a Visual Studio developer shell on Windows run

```powershell
cl /std:c++20 /O2 /DNDEBUG /EHsc /I native/src tools/benchmark.cpp /link Psapi.lib
.\benchmark.exe 22 70
```

The optional arguments are car count (1–32, default 22) and laps (5–500, default 70). Run each configuration as a new process so peak memory starts afresh. Repeat timings on the same host with a similar background load.

## Workload

- Each poll processes the full grid sequentially. Simulated time advances by 0.1 s without sleeping. Each 80 s lap contains four repeated 20 s sections. Cars start seven samples apart to spread out timing-line updates.
- Each section contains five seconds of 136 kW deployment, five seconds of neutral running, four seconds of 170 kW braking recovery and six seconds of partial throttle. A synthetic 4 MJ battery cycles between 40% and 23%. These imposed values exercise the Monza observation without assuming a cause. The power inputs are independent of planner output. Speed and position are separate test inputs.
- The player uses Race with native Hotlap. AI cars use native Medium with alternating gap inputs. Each vehicle learns sections and whole laps, contributes to shared geometry and runs strategy planning, response feedback and diagnostics. A unit gear cell with ideal readback stands in for game actuation.
- The first timing-line crossing starts whole-lap learning. The tool checks that each car reaches full section coverage and uses weighted planning. The checksum consumes outputs to prevent unused work from being optimised away. Timing and memory values are excluded from the checksum.

## 0.16 workload

The benchmark now includes private response learning, neutral-window prediction, tactical goals and the final energy cap. The deployment allowance is fixed at 6 MJ to exercise pacing without triggering an exhausted allowance. The three-lap response journal has a fixed limit of 2,048 intervals per vehicle. Power measurements are imposed, so this test cannot measure a lap-time gain.

## Historical reference measurements

Linux x86-64 test environment reporting Intel Xeon Platinum 8573C, GCC 14.2.0, flags above. Each column gives the median of three independent executions for 22 cars. The 70-lap run made 1,232,000 decisions across 56,000 grid polls, with 1,163,217 weighted allocations.

| Laps | Mean process CPU per grid poll (µs) | 99th percentile wall time per grid poll (µs) | Peak process RSS (MiB) |
| ---: | ---: | ---: | ---: |
| 5 | 7.47 | 48.06 | 3.25 |
| 30 | 7.95 | 51.81 | 7.50 |
| 70 | 8.38 | 55.91 | 14.13 |
| 130 | 7.91 | 49.24 | 23.88 |
| 160 | 9.54 | 81.90 | 24.13 |

Whole-lap history retains 128 completed laps and section history retains 16,384 passes per car. Once full, the lap learner rebuilds statistics when discarding an old lap. This adds work at timing-line crossings. The benchmark also stores one double per poll to calculate percentiles, adding about 0.18 MiB between 130 and 160 laps. Peak memory here includes the process, runtime, allocator and timing data. Windows reports peak working set. An unavailable measurement prints `nan`.

## Interpretation

The CPU interval covers the poll loop, including timing instrumentation. Wall times include scheduling delays. Peak memory is sampled before sorting timings. These results neither isolate the cost of the new diagnostics nor predict in-game FPS. The harness omits SDK reads, actual gear writes, callback dispatch, log formatting and disk I/O. It cannot establish vehicle behaviour or a guaranteed memory ceiling. For gameplay validation compare frame times and process memory with matched vehicle counts, once with trace capture disabled and once enabled.
