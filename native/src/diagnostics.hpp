#pragma once

#include <cmath>
#include <limits>

namespace ers {

// A sample measures the response to the PREVIOUS confirmed gear setting.
// The current command is recorded for the next sample only. The caller resets
// this observer on timeline changes (e.g. identity, flashback, pause).
struct DiagnosticSample {
    static constexpr double unknown = std::numeric_limits<double>::quiet_NaN();
    double step_s{}, deploy_w{unknown}, harvest_k_w{unknown}, throttle{}, brake{};
    int gear{}, raw_mode{}, strategy{-1};
    double applied_cell{unknown}, max_w{unknown};
    bool reserve_hold{};
    double deploy_left_j{unknown}, harvest_left_j{unknown};
};

struct DiagnosticResult {
    const char* flow{"UNKNOWN"};
    const char* outcome{"UNKNOWN"};
    const char* limit{"UNKNOWN"};
    double blocked_s{}, nominal_w{DiagnosticSample::unknown};
};

class Diagnostics {
    DiagnosticSample prior_{};
    double blocked_s_{};

    static bool known(double value) { return value >= 0 && std::isfinite(value); }

    static bool eligible(const DiagnosticSample& s) {
        return s.gear >= 1 && s.gear <= 8 && (s.raw_mode == 1 || s.raw_mode == 3) &&
               s.strategy >= 0 && s.strategy <= 2 && s.throttle >= .90f && s.throttle <= 1 &&
               s.brake >= 0 && s.brake <= .02f && known(s.deploy_w);
    }

public:
    DiagnosticResult observe(const DiagnosticSample& s) {
        DiagnosticResult result;
        // A neutral MGU-K reading alone establishes neither strategy intent
        // nor net battery flow. Keep it independent of command attribution.
        constexpr double active_w = 1000.;
        if (known(s.deploy_w) && known(s.harvest_k_w)) {
            const bool deploying = s.deploy_w >= active_w;
            const bool harvesting = s.harvest_k_w >= active_w;
            result.flow = deploying ? (harvesting ? "MIXED" : "DEPLOYING")
                                    : (harvesting ? "HARVESTING" : "NEUTRAL");
        }

        // Affirm an exhausted allowance only on an explicit zero. Do not
        // infer remaining headroom from the absence of a limit reading.
        if (s.deploy_left_j == 0)
            result.limit = s.harvest_left_j == 0 ? "BOTH" : "DEPLOY";
        else if (s.harvest_left_j == 0)
            result.limit = "HARVEST";
        else if (known(s.deploy_left_j) && known(s.harvest_left_j))
            result.limit = "NONE";

        const auto prev = prior_;
        prior_ = s;
        const bool stable = s.step_s > 0 && s.step_s <= .25 && eligible(prev) && eligible(s) &&
                            s.gear == prev.gear && s.raw_mode == prev.raw_mode &&
                            s.strategy == prev.strategy;
        if (stable && prev.applied_cell >= 0 && prev.applied_cell <= 1 &&
            known(prev.max_w) && prev.max_w > 0) {
            result.nominal_w = prev.applied_cell * prev.max_w;
            if (result.nominal_w == 0) {
                result.outcome = s.deploy_w >= active_w ? "RESIDUAL_DEPLOYMENT" :
                                 prev.reserve_hold ? "RESERVE_HOLD" : "ZERO_REQUEST";
            } else if (s.deploy_w < active_w && s.deploy_left_j == 0) {
                result.outcome = "LIMIT_REACHED";
            } else if (result.nominal_w >= 10000 && s.deploy_w < active_w) {
                // Sustained non-delivery is an observation, not proof of a game
                // override. It can occur with recovery, without it, or when
                // the recovery sensor is unavailable.
                blocked_s_ += s.step_s;
                result.blocked_s = blocked_s_;
                result.outcome = blocked_s_ + 1e-9 >= .5 ? "BLOCKED_DEPLOYMENT" : "LOW_DELIVERY";
                return result;
            } else if (s.deploy_w < .5 * result.nominal_w) {
                result.outcome = "PARTIAL_DELIVERY";
            } else if (s.deploy_w >= active_w) {
                result.outcome = "DELIVERING";
            }
        }
        blocked_s_ = 0;
        return result;
    }
};

} // namespace ers
