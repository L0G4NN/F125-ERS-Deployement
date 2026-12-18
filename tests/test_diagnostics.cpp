#include "diagnostics.hpp"

#include <cassert>
#include <string_view>

using namespace std::literals;

int main() {
    using ers::DiagnosticSample;
    using ers::Diagnostics;
    constexpr double nan = DiagnosticSample::unknown;
    constexpr DiagnosticSample full{.1, 0., 0., 1., 0., 8, 3, 1, 1., 350000., false, 900000., 800000.};

    // Monza: identical measured plateau, different prior commands.
    Diagnostics car;
    auto d = car.observe(full);
    assert(d.flow == "NEUTRAL"sv && d.outcome == "UNKNOWN"sv && std::isnan(d.nominal_w));
    for (int i = 1; i < 5; ++i) {
        d = car.observe(full);
        assert(d.outcome == "LOW_DELIVERY"sv && d.nominal_w == 350000);
        assert(std::abs(d.blocked_s - i * .1) < 1e-8);
    }
    d = car.observe(full);
    assert(d.flow == "NEUTRAL"sv && d.outcome == "BLOCKED_DEPLOYMENT"sv);
    auto sample = full;
    sample.harvest_k_w = 50000;
    d = car.observe(sample);
    assert(d.flow == "HARVESTING"sv && d.outcome == "BLOCKED_DEPLOYMENT"sv);
    sample.harvest_k_w = nan;
    assert(car.observe(sample).flow == "UNKNOWN"sv);
    sample = full;
    sample.reserve_hold = true;
    sample.applied_cell = 0;
    assert(car.observe(sample).outcome == "BLOCKED_DEPLOYMENT"sv);
    d = car.observe(full);
    assert(d.flow == "NEUTRAL"sv && d.outcome == "RESERVE_HOLD"sv);
    assert(d.nominal_w == 0 && d.blocked_s == 0);
    assert(car.observe(full).outcome == "LOW_DELIVERY"sv);

    // A delayed measurement follows the previous cell and maximum, even
    // when the new request differs or has no readback.
    sample = full;
    sample.applied_cell = .5;
    sample.max_w = 300000;
    car.observe(sample);
    sample = full;
    sample.deploy_w = 74000;
    d = car.observe(sample);
    assert(d.nominal_w == 150000 && d.flow == "DEPLOYING"sv && d.outcome == "PARTIAL_DELIVERY"sv);
    sample.deploy_w = 175000;
    sample.harvest_k_w = 1000;
    sample.applied_cell = 0;
    d = car.observe(sample);
    assert(d.flow == "MIXED"sv && d.outcome == "DELIVERING"sv);
    sample.harvest_k_w = 999;
    sample.deploy_w = 1000;
    assert(car.observe(sample).outcome == "RESIDUAL_DEPLOYMENT"sv);
    sample.deploy_w = 999;
    sample.applied_cell = nan;
    d = car.observe(sample);
    assert(d.flow == "NEUTRAL"sv && d.outcome == "ZERO_REQUEST"sv);
    assert(car.observe(full).outcome == "UNKNOWN"sv);

    // Exhaustion is distinct from unexplained non-delivery. Harvest exhaustion
    // by itself cannot explain a lack of deployment.
    sample = full;
    sample.deploy_left_j = 0;
    d = car.observe(sample);
    assert(d.limit == "DEPLOY"sv && d.outcome == "LIMIT_REACHED"sv);
    sample.harvest_left_j = 0;
    assert(car.observe(sample).limit == "BOTH"sv);
    sample.deploy_left_j = nan;
    d = car.observe(sample);
    assert(d.limit == "HARVEST"sv && d.outcome == "LOW_DELIVERY"sv);
    sample.harvest_left_j = -1;
    assert(car.observe(sample).limit == "UNKNOWN"sv);
    assert(car.observe(full).limit == "NONE"sv);

    // No attribution across a gap, shift, mode switch, lift or corrupt sensor.
    for (int i = 0; i < 10; ++i) {
        car = {};
        for (int j = 0; j < 5; ++j)car.observe(full);
        sample = full;
        switch (i) {
            case 0: sample.step_s = .251; break;
            case 1: sample.step_s = nan; break;
            case 2: sample.gear = 7; break;
            case 3: sample.raw_mode = 1; break;
            case 4: sample.strategy = 2; break;
            case 5: sample.throttle = .89; break;
            case 6: sample.brake = .1; break;
            case 7: sample.deploy_w = -1; break;
            case 8: sample.deploy_w = nan; break;
            case 9: sample.raw_mode = 2; break;
        }
        d = car.observe(sample);
        assert(d.outcome == "UNKNOWN"sv && d.blocked_s == 0);
        if (i == 7 || i == 8)assert(d.flow == "UNKNOWN"sv);
        assert(car.observe(full).blocked_s <= .1);
    }
    for (double bad : {-1., 1.01, nan}) {
        sample = full;
        sample.applied_cell = bad;
        car.observe(sample);
        assert(std::isnan(car.observe(full).nominal_w));
    }
}
