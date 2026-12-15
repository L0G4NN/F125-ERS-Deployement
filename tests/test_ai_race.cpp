#include "adaptive.hpp"
#include "straight_assist.hpp"
#include <cassert>
#include <cmath>
using namespace ers;

int main(){
    const SocSetpoints base{.05,.80,.15};
    AiStrategyState car;
    const auto choose=[&](double soc,AiRaceContext context={}){
        const auto mode=ai_strategy(car,StrategySession::race,QualifyingPhase::unknown,soc,base,context);
        assert(mode);
        return car.intent;
    };
    assert(choose(.30)==AiIntent::race);
    assert(choose(.30,{999,1001})==AiIntent::attack);
    assert(choose(.23,{1250,-1})==AiIntent::attack);
    assert(choose(.22,{900,400})==AiIntent::defend);
    assert(choose(.17,{900,400})==AiIntent::race);
    assert(choose(.30,{-1,0})==AiIntent::race);
    assert(choose(.30,{1200,1301})==AiIntent::race);
    assert(choose(.45)==AiIntent::push);
    assert(choose(.31)==AiIntent::push);
    assert(choose(.26)==AiIntent::race);
    assert(choose(.35,{-1,-1,false,.025})==AiIntent::push);
    assert(choose(.05,{900,400})==AiIntent::charge);
    assert(choose(.14)==AiIntent::charge);
    assert(choose(.15)==AiIntent::race);
    assert(choose(.20,{-1,-1,true})==AiIntent::final_push);
    assert(choose(.04,{-1,-1,true})==AiIntent::charge);
    assert(choose(.09,{-1,-1,true})==AiIntent::charge);
    assert(choose(.11,{-1,-1,true})==AiIntent::final_push);
    assert(!ai_strategy(car,StrategySession::race,QualifyingPhase::unknown,NAN,base));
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
    assert(request(base,{})==.45f);
    assert(request(base,{800})==.65f);
    assert(request(base,{-1,700})==.65f);
    assert(request(base,{800},0,10)<=.23f);
    assert(request({.05,.80,.20},{800},350000)<=.50f);
    assert(request({.05,.80,.30},{},350000)==0);
    assert(request(base,{-1,-1,true})==.65f);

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
