#pragma once
#include <algorithm>

#include "core/Types.hpp"

namespace uaro::net {

// bProxy: the player's action goes before the bot's (S. 23.12: «приоритет действия ... пока действие не закончится,
// не действует бот»). Told every packet the player's side sends and, once per frame, what the character is doing;
// busy() says whether an action of the PLAYER is still running. What the bot itself started never counts.
class BProxyPriority {
public:
    struct State {
        bool moving = false;       // the character is walking
        u32 target = 0;            // the unit the player's click attacks (0 = none / dead / out of sight)
        u32 pickup = 0;            // the ground item the player's click goes for
        bool sitting = false;
        bool window = false;       // an NPC dialog, shop, trade, storage or vending window is up
        double skillUntil = 0.0;   // our cast and the delay after it end here
        double lastHit = 0.0;      // our last blow on a unit
    };

    void reset() { *this = BProxyPriority{}; }

    // A packet the player's side sent (never the bot's). `n` bytes at p.
    void onPlayerPacket(const u8* p, usize n, double now) {
        if (n < 2) return;
        switch (p[0] | p[1] << 8) {
            case 0xa7:  // walk
                walk_ = true, walkAt_ = now, sit_ = false;
                break;
            case 0x190:  // act: attack once / keep attacking / sit / stand
                if (n >= 19) {
                    if (p[18] == 2) sit_ = true, sitAt_ = now;
                    else if (p[18] == 3) sit_ = false;
                    else actAt_ = now;
                }
                break;
            case 0x72: case 0x113: case 0x7e:  // skill on a unit / on the ground
                skillAt_ = now;
                break;
            case 0x90: case 0xc5: case 0x94: case 0xf7: case 0xb8: case 0xb9:  // NPC, shop, storage
            case 0x143: case 0x1d5: case 0xe4: case 0xe6:  // input, trade
                windowMine_ = true;
                break;
            case 0xf3: case 0x9f:  // chat (@storage), an item: may open a window, but does not take the bot's over
                if (!windowUp_) windowMine_ = true;
                break;
            default:
                break;
        }
    }
    // The bot opened (or works in) an NPC dialog / shop / storage: a window that comes up now is the bot's.
    void onBotPacket(const u8* p, usize n) {
        if (n < 2 || windowUp_) return;  // the player's window stays the player's
        switch (p[0] | p[1] << 8) {
            case 0x90: case 0xc5: case 0xf3: case 0x9f: case 0xe4: case 0xe6: case 0x12f: case 0x1b2:
                windowMine_ = false;
                botAt_ = now_;
                break;
            default: break;
        }
    }

    bool busy(const State& s, double now) {
        windowUp_ = s.window;
        now_ = now;
        if (s.window && !windowMine_) botAt_ = now;
        // the target / item is new, or something still happens: walking, hitting, casting
        if (s.target != target_ || s.pickup != pickup_) aimAt_ = now;
        target_ = s.target, pickup_ = s.pickup;
        if (s.moving) moveAt_ = now;
        if (walk_ && !s.moving && now - walkAt_ > kAnswer) walk_ = false;  // arrived, or the server refused it
        if (sit_ && !s.sitting && now - sitAt_ > kAnswer) sit_ = false;    // stood up: by a hit or by the player
        const double skillEnd = std::max(s.skillUntil, skillAt_ + kAnswer);
        stuck_ = (s.target || s.pickup) &&
                 now - std::max({aimAt_, moveAt_, actAt_ - kStuck + kAnswer, s.lastHit, s.skillUntil}) > kStuck;
        const bool act = (s.window && windowMine_) || walk_ || sit_ || (skillAt_ > 0.0 && now < skillEnd) ||
                         ((s.target || s.pickup) && !stuck_);
        // Nothing up: the next window is the player's unless the bot asks. The answer takes a while, and a Kafra closes
        // her dialog before the storage opens, so what the bot asked for stays the bot's for some time.
        if (!s.window && !act && now - botAt_ > kBotWindow) windowMine_ = true;
        if (act) lastBusy_ = now;
        return act || now - lastBusy_ < kSettle;
    }
    // The click's target cannot be reached: the caller forgets it, the bot goes on.
    bool stuck() const { return stuck_; }

private:
    static constexpr double kAnswer = 0.7;  // the server's answer to a request may take this long
    static constexpr double kStuck = 6.0;
    static constexpr double kBotWindow = 3.0;
    static constexpr double kSettle = 0.25;  // between two clicks of the player the bot does not jump in
    double walkAt_ = -100.0, sitAt_ = -100.0, actAt_ = -100.0, skillAt_ = -100.0, aimAt_ = -100.0, moveAt_ = -100.0,
           lastBusy_ = -100.0, botAt_ = -100.0, now_ = 0.0;
    u32 target_ = 0, pickup_ = 0;
    bool walk_ = false, sit_ = false, windowMine_ = true, windowUp_ = false, stuck_ = false;
};

}  // namespace uaro::net
