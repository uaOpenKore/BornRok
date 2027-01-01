#pragma once
#include <algorithm>

namespace uaro {

// How much of the fine detail is drawn, by how busy the GPU is (S. 26.12 «уменьшать или отключать … если нагрузка вырастает
// больше 90 % гпу»). First the neighbour maps' small things give way (over 80 %, S. 21.12), then the reach of the relief, the
// gloss, the thick crowns and the full grass tufts round the player (over 90 %). Both come back slowly, the player's first.
//
// load = the game's own GPU time over the frame's time. An integrated card under a fps cap slows its clock until a light
// scene too takes some 67 % of the frame (S.'s log 26.12: 11.2 ms of 16.7 everywhere), so "idle" starts at 72 %: with the
// old 55 % what was taken away never came back.
struct DetailGovernor {
    static constexpr float kFarMin = 0.25f, kFarBusy = 0.80f, kNearBusy = 0.90f, kIdle = 0.72f;
    static constexpr float kSettle = 8.0f, kSustained = 1.5f, kWait = 5.0f, kClimb = 0.1f;  // seconds; per second
    float nearby = 1.0f;  // 1 = full reach, 0 = none
    float beyond = 1.0f;  // the neighbour maps', kFarMin..1

    // A map was entered: its textures go up and the card wakes from its low clock, 15-16 ms a frame for a second or two in
    // fields that then take 8 (S.'s log of 0.0.986: every warp cut the detail and it stayed at a quarter).
    void mapChanged() {
        settle_ = kSettle;
        hold_ = 0.0f;
        wait_ = kWait;
        busyFor_ = nearBusyFor_ = 0.0f;
    }

    void step(float load, float dt) {
        if (settle_ > 0.0f) {
            settle_ -= dt;
            return;
        }
        hold_ = std::max(0.0f, hold_ - dt);
        sinceClimb_ += dt;
        busyFor_ = load > kFarBusy ? busyFor_ + dt : 0.0f;  // a peak is not a load
        nearBusyFor_ = load > kNearBusy ? nearBusyFor_ + dt : 0.0f;
        const bool cutFar = busyFor_ > kSustained && beyond > kFarMin;
        const bool cutNear = !cutFar && nearBusyFor_ > kSustained && nearby > 0.0f;
        if (cutFar || cutNear) {
            if (cutFar) beyond = std::max(kFarMin, beyond - 0.5f * dt);
            else nearby = std::max(0.0f, nearby - 0.25f * dt);
            // too much again right after some came back: wait longer before the next try, so it does not breathe
            if (sinceClimb_ < 30.0f) wait_ = std::min(wait_ * 2.0f, 120.0f);
            sinceClimb_ = 1.0e6f;
            hold_ = wait_;
        } else if (load > kFarBusy) {
            hold_ = wait_;  // the pause runs from the end of the load
        } else if (load < kIdle && hold_ <= 0.0f && (nearby < 1.0f || beyond < 1.0f)) {
            if (nearby < 1.0f) nearby = std::min(1.0f, nearby + kClimb * dt);
            else beyond = std::min(1.0f, beyond + kClimb * dt);
            sinceClimb_ = 0.0f;
        } else if (nearby >= 1.0f && beyond >= 1.0f && sinceClimb_ > 60.0f) {
            wait_ = kWait;
        }
    }

private:
    float hold_ = 0.0f, wait_ = kWait, sinceClimb_ = 1.0e6f;  // seconds
    float settle_ = 0.0f, busyFor_ = 0.0f, nearBusyFor_ = 0.0f;
};

// The sun's live shadows on "auto" (S. 30.12 «пусть включается само если у видеокарты нагрузка меньше 40%»): a PC
// starts with them on; they go once the card is over 80 % and come back after a few seconds under 40 %, the next try
// waiting longer each time.
struct ShadowGovernor {
    static constexpr float kFree = 0.40f, kBusy = 0.80f, kFreeFor = 5.0f, kBusyFor = 2.0f, kSettle = 8.0f;
    bool on = false;

    explicit ShadowGovernor(bool startOn = false) : on(startOn) {}
    void mapChanged() { settle_ = kSettle, freeFor_ = busyFor_ = 0.0f; }

    void step(float load, float dt) {
        if (settle_ > 0.0f) {
            settle_ -= dt;
            return;
        }
        pause_ = std::max(0.0f, pause_ - dt);
        freeFor_ = load < kFree ? freeFor_ + dt : 0.0f;
        busyFor_ = load > kBusy ? busyFor_ + dt : 0.0f;
        if (!on && freeFor_ > kFreeFor && pause_ <= 0.0f) {
            on = true;
        } else if (on && busyFor_ > kBusyFor) {
            on = false;
            pause_ = wait_;
            wait_ = std::min(wait_ * 2.0f, 960.0f);
        }
    }

private:
    float settle_ = 0.0f, freeFor_ = 0.0f, busyFor_ = 0.0f, pause_ = 0.0f, wait_ = 60.0f;  // seconds
};

// The last step for a card that still can't hold the frame rate with the fine detail and the shadows gone (S. 30.12, from
// uaRO-HD): the 3D view is drawn smaller, the interface stays sharp. It goes down from the player's own render scale by one
// step at a time, never under half, and comes back when the larger picture would fit the frame.
// A picture drawn larger than the screen goes first, before any detail (S.'s log 01.01, a 780M at 2: 164 freezes by the GPU
// at 2, none while it was 1.5; the detail went instead, a second too late each time).
struct ScaleGovernor {
    static constexpr float kSteps[] = {2.0f, 1.5f, 1.0f, 0.75f, 0.5f};
    static constexpr float kBusy = 0.95f, kFits = 0.80f, kIdle = 0.72f, kBusyFor = 3.0f, kLargeBusyFor = 0.7f, kFitsFor = 5.0f, kIdleFor = 10.0f, kSettle = 8.0f;
    float scale = 1.0f;  // drawn now

    void start(float chosen) {
        chosen_ = scale = chosen;
        settle_ = 2.0f;
        busyFor_ = fitsFor_ = idleFor_ = pause_ = 0.0f;
        wait_ = 60.0f;
    }
    float chosen() const { return chosen_; }
    void mapChanged() { settle_ = kSettle, busyFor_ = fitsFor_ = idleFor_ = 0.0f; }

    // load as for DetailGovernor; detailGone: nothing cheaper is left to take away; detailFull: all of it is back
    void step(float load, float dt, bool detailGone, bool detailFull) {
        if (settle_ > 0.0f) {
            settle_ -= dt;
            return;
        }
        pause_ = std::max(0.0f, pause_ - dt);
        const bool large = scale > 1.001f;
        busyFor_ = load > kBusy && (large || detailGone) ? busyFor_ + dt : 0.0f;
        const float up = above();
        const float ratio = up / scale;
        fitsFor_ = scale < chosen_ && detailFull && load * ratio * ratio < kFits ? fitsFor_ + dt : 0.0f;
        // An integrated card slows its clock and shows some 67 % under any scene: there a larger picture is only tried.
        idleFor_ = scale < chosen_ && detailFull && load < kIdle ? idleFor_ + dt : 0.0f;
        if (busyFor_ > (large ? kLargeBusyFor : kBusyFor) && scale > kSteps[4]) {
            for (const float s : kSteps)
                if (s < scale - 0.01f) {
                    scale = s;
                    break;
                }
            pause_ = wait_;
            wait_ = std::min(wait_ * 2.0f, 960.0f);
            again();
        } else if (pause_ <= 0.0f && (fitsFor_ > kFitsFor || idleFor_ > kIdleFor)) {
            scale = up;
            again();
        }
    }

private:
    float above() const {  // the next larger step, the player's own at most
        float up = chosen_;
        for (const float s : kSteps)
            if (s > scale + 0.01f && s < up) up = s;
        return up;
    }
    void again() { settle_ = 2.0f, busyFor_ = fitsFor_ = idleFor_ = 0.0f; }  // the GPU time of the new size first
    float chosen_ = 1.0f;
    float settle_ = 0.0f, busyFor_ = 0.0f, fitsFor_ = 0.0f, idleFor_ = 0.0f, pause_ = 0.0f, wait_ = 60.0f;  // seconds
};

}  // namespace uaro
