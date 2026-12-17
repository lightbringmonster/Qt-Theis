#include "AllyAI.h"
#include <algorithm>
#include <cmath>

namespace {
constexpr float EnemyRadius = 18;
constexpr float BossRadius = 37;
constexpr float AllyMinX = 30, AllyMaxX = 510;
constexpr float AllyMinY = 60, AllyMaxY = 684; // 可活动范围，允许从高位复活后返回
constexpr float AllyHomeMinY = 430; // 常规站位不低于玩家常用的下半场

// 只用当前局面推算接下来 16 帧的最近距离；数值越大代表该候选路线越危险。
float bulletRisk(const GameEngine &e, QVector2D origin, QVector2D move)
{
    if (e.ally.invincible > 20)
        return 0;
    float risk = 0;
    for (const auto &b : e.bullets) {
        const QVector2D d = b.pos - origin;
        if (d.lengthSquared() > 160 * 160)
            continue;
        // 预警弹在真正起飞前停在原地，不能按当前速度提前判断。
        QVector2D v = b.vel - move;
        if (b.motion == Motion::Delayed && b.age <= GameEngine::Delay)
            v = -move;
        const float t = std::clamp(-QVector2D::dotProduct(d, v)
            / std::max(0.001f, v.lengthSquared()), 0.f, 16.f);
        const float gap = (d + t * v).length() - b.radius - GameEngine::HitRadius;
        risk += std::max(0.f, 14 - gap) * 10.f;
        if (gap < 3)
            risk += (3 - gap) * (18 - t) * 90;
    }
    return risk;
}

float bodyRisk(const GameEngine &e, QVector2D p)
{
    float risk = 0;
    if (e.phase && e.phaseFrame >= GameEngine::Intro) {
        const float gap = (p - e.boss).length() - BossRadius - GameEngine::HitRadius;
        if (gap < 18)
            risk += (18 - gap) * 60;
    }
    for (const auto &enemy : e.enemies) {
        const float gap = (p - enemy.pos).length() - EnemyRadius - GameEngine::HitRadius;
        if (gap < 18)
            risk += (18 - gap) * 60;
    }
    return risk;
}

// 当前站位是否已经处于短期危险中，用来切换「避险」状态。
bool immediateThreat(const GameEngine &e)
{
    if (e.ally.invincible > 20)
        return false;
    if (e.phase && e.phaseFrame >= GameEngine::Intro) {
        if ((e.ally.pos - e.boss).length() < BossRadius + GameEngine::HitRadius + 14)
            return true;
    }
    for (const auto &enemy : e.enemies) {
        if ((e.ally.pos - enemy.pos).length() < EnemyRadius + GameEngine::HitRadius + 14)
            return true;
    }
    for (const auto &b : e.bullets) {
        const QVector2D d = b.pos - e.ally.pos;
        if (d.lengthSquared() > 60 * 60)
            continue;
        const QVector2D v = (b.motion == Motion::Delayed && b.age <= GameEngine::Delay)
            ? QVector2D{} : b.vel;
        const float t = std::clamp(-QVector2D::dotProduct(d, v)
            / std::max(0.001f, v.lengthSquared()), 0.f, 18.f);
        const float gap = (d + t * v).length() - b.radius - GameEngine::HitRadius;
        if (gap < 10)
            return true;
    }
    return false;
}
}

// 本地规则 AI 的台词池只用于降级和纯本地双人模式，不依赖网络。
AllyPlan LocalRuleAI::decide(const GameEngine &engine, AllyEvent event)
{
    AllyPlan plan;
    switch (event) {
    case AllyEvent::Start:
        plan.line = QStringLiteral("协同开始，我来掩护你。");
        break;
    case AllyEvent::BossPhase:
        plan.focus = engine.phase >= 2 ? AllyPlan::Focus::Guard : AllyPlan::Focus::Attack;
        plan.style = engine.phase >= 3 ? AllyPlan::Style::Cautious : AllyPlan::Style::Balanced;
        plan.line = engine.phase == 1 ? QStringLiteral("首领现身，留意弹幕。")
            : engine.phase == 2 ? QStringLiteral("第二形态，不要被花弹围住。")
            : QStringLiteral("最终形态，坚持住。");
        break;
    case AllyEvent::LowHealth:
        plan.style = AllyPlan::Style::Cautious;
        plan.focus = AllyPlan::Focus::Guard;
        plan.line = engine.lives <= 1 ? QStringLiteral("生命不多了，先求稳。")
            : QStringLiteral("友机耐久告急，我会更谨慎。");
        break;
    case AllyEvent::Finish:
        plan.line = engine.cleared ? QStringLiteral("协力通关，漂亮。")
                                   : QStringLiteral("这一局到这里，下次再来。");
        break;
    }
    plan_ = plan;
    return plan;
}

// 每帧只做一次局部规划，不阻塞主循环，也不保存随机种子。
Input LocalRuleAI::next(const GameEngine &e)
{
    if (e.mode == GameMode::Single || !e.ally.active)
        return {};

    const bool hasTarget = e.phase || !e.enemies.isEmpty();
    if (immediateThreat(e))
        evadeHold_ = 20;
    else if (evadeHold_ > 0)
        --evadeHold_;

    if (!hasTarget)
        state_ = State::Follow;
    else if (evadeHold_ > 0)
        state_ = State::Evade;
    else if (e.lives <= 1 || plan_.focus == AllyPlan::Focus::Guard)
        state_ = State::Guard;
    else
        state_ = State::Attack;

    float targetX = 270;
    if (e.phase) {
        targetX = e.boss.x();
    } else if (!e.enemies.isEmpty()) {
        targetX = e.enemies.first().pos.x();
        float nearest = std::abs(targetX - e.ally.pos.x());
        for (const auto &enemy : e.enemies) {
            const float distance = std::abs(enemy.pos.x() - e.ally.pos.x());
            if (distance < nearest) {
                nearest = distance;
                targetX = enemy.pos.x();
            }
        }
    }
    const float side = e.ally.pos.x() < e.player.x() ? -1.f : 1.f;
    const float homeX = std::clamp(e.player.x() + 52.f * side, AllyMinX, AllyMaxX);
    const float homeY = std::clamp(e.player.y() + 52.f, AllyHomeMinY, AllyMaxY);

    float aimWeight = 0, followWeight = 0, riskScale = 1;
    switch (state_) {
    case State::Attack:
        aimWeight = 1;
        break;
    case State::Guard:
        aimWeight = 0.8f;
        followWeight = 0.7f;
        break;
    case State::Follow:
        followWeight = 1;
        break;
    case State::Evade:
        riskScale = 1.5f;
        break;
    }
    if (plan_.style == AllyPlan::Style::Aggressive) {
        aimWeight *= 1.3f;
        riskScale *= 0.85f;
    } else if (plan_.style == AllyPlan::Style::Cautious) {
        aimWeight *= 0.8f;
        followWeight *= 1.15f;
        riskScale *= 1.25f;
    }
    if (plan_.focus == AllyPlan::Focus::Evade)
        riskScale *= 1.25f;
    if (plan_.focus == AllyPlan::Focus::Guard)
        followWeight *= 1.2f;

    Input best;
    float bestCost = 1e9f;
    auto consider = [&](int dx, int dy, float speed, bool slow) {
        const QVector2D dir(dx, dy);
        const QVector2D move = dir.normalized() * speed;
        const QVector2D end = e.ally.pos + 12.f * move;
        if (end.x() < AllyMinX || end.x() > AllyMaxX
            || end.y() < AllyMinY || end.y() > AllyMaxY)
            return;
        float cost = riskScale * bulletRisk(e, e.ally.pos, move)
                   + bodyRisk(e, end);
        if (state_ == State::Attack || state_ == State::Guard)
            cost += aimWeight * std::abs(end.x() - targetX);
        if (state_ == State::Attack)
            cost += 0.48f * std::abs(end.y() - homeY);
        if (state_ == State::Guard || state_ == State::Follow)
            cost += followWeight * (std::abs(end.x() - homeX)
                                  + 0.6f * std::abs(end.y() - homeY));
        if (state_ == State::Evade)
            cost += 0.05f * std::abs(end.y() - homeY);
        if (cost < bestCost) {
            bestCost = cost;
            best = {dx < 0, dx > 0, dy < 0, dy > 0, slow, false};
        }
    };

    consider(0, 0, 0, false);
    for (float speed : {4.8f, 2.f}) {
        for (int dy = -1; dy <= 1; ++dy) {
            for (int dx = -1; dx <= 1; ++dx) {
                if (dx == 0 && dy == 0)
                    continue;
                consider(dx, dy, speed, speed == 2.f);
            }
        }
    }
    return best;
}

void LocalRuleAI::reset()
{
    plan_ = AllyPlan{};
    state_ = State::Follow;
    evadeHold_ = 0;
}

QString LocalRuleAI::stateName(State state)
{
    switch (state) {
    case State::Follow: return QStringLiteral("跟随");
    case State::Attack: return QStringLiteral("攻击");
    case State::Evade: return QStringLiteral("避险");
    case State::Guard: return QStringLiteral("护主");
    }
    return {};
}

QString LocalRuleAI::eventName(AllyEvent event)
{
    switch (event) {
    case AllyEvent::Start: return QStringLiteral("start");
    case AllyEvent::BossPhase: return QStringLiteral("boss_phase");
    case AllyEvent::LowHealth: return QStringLiteral("low_health");
    case AllyEvent::Finish: return QStringLiteral("finish");
    }
    return {};
}
