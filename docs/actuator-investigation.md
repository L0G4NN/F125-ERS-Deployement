# ERS actuator investigation — development note

The current Swofty SDK header `packages/sdk/include/swofty_api.h` documents ERS car-operations fields: maximum deployment power (W), per-lap deployment/harvest limits (J), harvest efficiency, per-mode/per-gear deployment fractions and scale layers. The comments say the game reads the power-unit fields every step and maps raw modes 0 none, 1 medium, 2 overtake, 3 hotlap. This is more specific than a generic memory-write interface. It does not establish a supported instantaneous command for a single zone or prove AI parity. The header comment refers to version 7 fields, so runtime table capability and installed SDK release must be checked; do not infer support from compile-time constants alone.

Before active control:
- Confirm Steam/EA build support, runtime version, field availability and actual ownership of the native gear/track factors.
- Read stock values only; verify car-ops index-to-live vehicle identity (do not equate them without evidence).
- Compare stock AI and player speed/SOC traces. Determine whether changing the gear fraction affects AI baked data, and whether mode changes and boost are correctly preserved.
- Demonstrate exclusive scoped layers, exact restoration at zone exit/session end/unload, and safe failure/rollback before any live experiments.
- Keep native limits/harvesting intact until separately verified. Never write a guessed offset or use observed SOC decline as the maximum permissible deployment.

Source: https://github.com/Swofty-Developments/SwoftyLauncher/blob/main/packages/sdk/include/swofty_api.h
