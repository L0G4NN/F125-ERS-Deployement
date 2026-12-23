#include "adaptive.hpp"
#include "straight_assist.hpp"
#include <cassert>
#include <cmath>
using namespace ers;

int main(){
    const SocSetpoints player{}, ai_base{.05,.80,.15};
    AiStrategyState car;
    const auto choose=[&](double soc,AiRaceContext context={},StrategyMode expected=StrategyMode::race){
        context.player=true;
        const auto mode=ai_strategy(car,StrategySession::race,QualifyingPhase::unknown,soc,player,context);
        assert(mode==expected);
        return car.intent;
    };
    assert(choose(.30)==AiIntent::race);
    assert(choose(.30,{1501,0})==AiIntent::race);
    assert(choose(.30,{1500,0})==AiIntent::prepare_attack);
    assert(car.targets(player).finish==.25 && car.soft_target(player)==.45 && !car.pressing());
    assert(choose(.25,{1600,0})==AiIntent::prepare_attack);
    assert(choose(.24,{900,0})==AiIntent::prepare_attack);
    assert(choose(.30,{1000,0})==AiIntent::attack);
    assert(std::abs(car.targets(player).finish-.15)<1e-9 && car.pressing());
    assert(choose(.23,{1250,-1})==AiIntent::attack);
    assert(choose(.22,{900,800})==AiIntent::attack);
    assert(choose(.22,{900,700})==AiIntent::defend);
    assert(choose(.16,{900,400})==AiIntent::recover);
    assert(car.targets(player).finish==.25 && car.soft_target(player)==.40 && !car.pressing());
    const AiRaceContext close_behind{.behind_ms=800,.step_s=.25};
    for(int tick=0;tick<7;++tick)assert(choose(.40,close_behind)==AiIntent::recover);
    assert(choose(.40,close_behind)==AiIntent::defend);
    assert(choose(.30,{-1,1310})==AiIntent::recover);
    for(int tick=0;tick<31;++tick)assert(choose(.28,{.step_s=.25})==AiIntent::recover);
    assert(choose(.28,{.step_s=.25})==AiIntent::race);

    // One missing sample stays inside the active tactic. A longer interruption
    // returns to the normal plan without treating missing telemetry as a lost battle.
    assert(choose(.30,{900})==AiIntent::attack);
    for(int tick=0;tick<6;++tick)assert(choose(.30,{-1,0})==AiIntent::attack);
    assert(choose(.30,{-1,0})==AiIntent::race);
    assert(choose(.30,{-1,1350})==AiIntent::prepare_defend);
    assert(choose(.30,{-1,0})==AiIntent::prepare_defend);
    assert(choose(.30,{-1,1750})==AiIntent::race);

    assert(choose(.35)==AiIntent::race);
    assert(choose(.45)==AiIntent::push);
    assert(choose(.31)==AiIntent::push);
    assert(choose(.26)==AiIntent::race);
    assert(choose(.35,{-1,-1,false,.025})==AiIntent::push);
    assert(choose(.05,{900,400},StrategyMode::charge)==AiIntent::charge);
    assert(choose(.24,{},StrategyMode::charge)==AiIntent::charge);
    assert(choose(.25)==AiIntent::race);
    assert(choose(.20,{.penultimate=true})==AiIntent::penultimate_push);
    assert(std::abs(car.targets(player).finish-.14)<1e-9);
    assert(choose(.20,{.final_lap=true},StrategyMode::qualify)==AiIntent::final_push);
    assert(std::abs(car.soft_target(player)-.075)<1e-9);
    assert(choose(.70,{.ahead_ms=900,.final_lap=true,.safety_car=true},StrategyMode::charge)==AiIntent::safety_charge);
    assert(car.soft_target(player)==.80);
    assert(choose(.70,{.final_lap=true},StrategyMode::qualify)==AiIntent::final_push);
    assert(choose(.04,{.final_lap=true},StrategyMode::charge)==AiIntent::charge);
    assert(choose(.09,{.final_lap=true},StrategyMode::charge)==AiIntent::charge);
    assert(choose(.11,{.final_lap=true},StrategyMode::qualify)==AiIntent::final_push);
    assert(!ai_strategy(car,StrategySession::race,QualifyingPhase::unknown,NAN,player));
    assert(car.intent==AiIntent::none);

    assert(ai_strategy(car,StrategySession::race,QualifyingPhase::unknown,.25,ai_base)==StrategyMode::race);
    assert(car.intent==AiIntent::race && car.soft_target(ai_base)==.15);
    const SocSetpoints custom{.20,.35,.30};
    assert(ai_strategy(car,StrategySession::race,QualifyingPhase::unknown,.30,custom,{1400})==StrategyMode::race);
    assert(car.intent==AiIntent::prepare_attack);
    assert(car.targets(custom).minimum==.20 && car.targets(custom).finish==.30 && car.soft_target(custom)==.35);
    assert(ai_strategy(car,StrategySession::qualifying,QualifyingPhase::flying_lap,.30,custom,{1400})==StrategyMode::qualify);
    assert(car.intent==AiIntent::none);

    // Same straight at 30% SOC. Compare the requested gear multipliers after
    // rounding, with no measured power, learned horizon or trajectory error.
    const auto request=[&](SocSetpoints points,AiRaceContext ctx,double power=0.,double horizon=0.){
        AiStrategyState ai;
        const auto mode=ai_strategy(ai,StrategySession::race,QualifyingPhase::unknown,.30,points,ctx).value();
        StrategyInput input{mode,ai.targets(points),.5,6000,75,1.2e6,4e6,power,350000,1,0,.1,true,.30,ai.pressing()};
        auto plan=plan_strategy(input).value();
        Response response;
        response.adjust(plan,input,7,1,0,horizon);
        return StraightAssist::quantize(plan.scale,1.f);
    };
    assert(request({},{})==.15f);
    assert(request(ai_base,{})==.45f);
    assert(request(ai_base,{800})==.65f);
    assert(request(ai_base,{-1,700})==.65f);
    assert(request(ai_base,{800},0,10)<=.23f);
    assert(request({.05,.80,.20},{800},350000)<=.50f);
    assert(request({.05,.80,.30},{},350000)==0);
    assert(request(ai_base,{-1,-1,true})==.65f);

    // Reuse two consecutive completed laps. A flashback must remove the gain
    // immediately, and partial or stock-only laps cannot trigger it.
    Learner learner;
    const auto feed=[&](bool control){
        for(int i=0;i<=300;++i){
            EnergyPoint p{i/100,1,(i%100)/100.,1.2e6+1200*i,4e6,.1,true,control,1,0,0,350000};
            learner.feed(p);
        }
    };
    feed(true);
    assert(std::abs(learner.recent_gain(3)-.03)<1e-9);
    assert(learner.recent_gain(4)==0);
    learner.rewind(2);
    assert(learner.recent_gain(3)==0);
    learner.reset();
    feed(false);
    assert(learner.recent_gain(3)==0);
}
