// Buttons that do more when held: the frame step's and the settings' reset.
#pragma once

namespace pm {

// The frame step: one step per press, and a steady run of them while it's held.
struct StepKey {
    bool prev = false;
    float t = 0;  // until the next one while held
    static constexpr float WAIT = 0.4f, EVERY = 0.1f;
    // Once per frame; true when the world should move on by one frame.
    bool frame(bool held, bool frozen, float dt) {
        bool fresh = held && !prev;
        prev = held;
        if (!held || !frozen) {
            t = -1;  // still held when the freeze starts: nothing until it's pressed again
            return false;
        }
        if (fresh) {
            t = WAIT;
            return true;
        }
        if (t < 0 || (t -= dt) > 0) return false;
        t += EVERY;
        if (t <= 0) t = EVERY;
        return true;
    }
};

// The settings' reset: the row on the press, the whole tab once it's been held.
struct ResetKey {
    enum What { NONE, ROW, TAB };
    bool prev = false;
    float t = -1;  // how long this press has lasted; below 0: used up
    static constexpr float HOLD = 0.6f;
    What frame(bool held, bool open, float dt) {
        bool fresh = held && !prev;
        prev = held;
        if (!held || !open) {
            t = -1;
            return NONE;
        }
        if (fresh) {
            t = 0;
            return ROW;
        }
        if (t < 0 || (t += dt) < HOLD) return NONE;
        t = -1;
        return TAB;
    }
};

}  // namespace pm
