#pragma once

#include "GameEngine.h"
#include <QString>

// 高阶计划只由低频事件更新；LLM 与本地规则都产出同一种结构，不直接操作飞机。
struct AllyPlan {
    enum class Style { Balanced, Aggressive, Cautious };
    enum class Focus { Attack, Evade, Guard };
    Style style = Style::Balanced;
    Focus focus = Focus::Attack;
    QString line;
};

enum class AllyEvent { Start, BossPhase, LowHealth, Finish };

// 高层决策接口。飞控仍由 LocalRuleAI 每帧执行。
class AllyDecision {
public:
    virtual ~AllyDecision() = default;
    virtual AllyPlan decide(const GameEngine &engine, AllyEvent event) = 0;
};

// 只依赖当前局面输出与真人一致的按键快照，不读取系统时间、不使用随机源。
// 出招以 AutoPlay 测试中的候选评分法为基础，再加入状态机与友机/玩家间距约束。
class LocalRuleAI : public AllyDecision {
public:
    enum class State { Follow, Attack, Evade, Guard };

    AllyPlan decide(const GameEngine &engine, AllyEvent event) override;
    Input next(const GameEngine &engine);
    void reset();
    void setPlan(const AllyPlan &plan) { plan_ = plan; }
    const AllyPlan &plan() const { return plan_; }
    State state() const { return state_; }
    static QString stateName(State state);
    static QString eventName(AllyEvent event);

private:
    AllyPlan plan_;
    State state_ = State::Follow;
    int evadeHold_ = 0;
};
