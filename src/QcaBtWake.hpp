#pragma once

// A wake can enumerate a completely new USB device. Its start() has already
// verified the firmware and released the device to the Bluetooth stack.
// Only a driver instance which observed suspend needs a second USB session.
class QcaBtWake {
    enum State : unsigned { Attached, Suspended, Awake };
    unsigned state = Attached;

public:
    enum class Action { None, VerifiedOnAttach, Check };
    void willSleep() { __atomic_store_n(&state, Suspended, __ATOMIC_RELEASE); }
    void cancelled() { __atomic_store_n(&state, Awake, __ATOMIC_RELEASE); }
    Action poweredOn() {
        switch (__atomic_exchange_n(&state, Awake, __ATOMIC_ACQ_REL)) {
            case Suspended: return Action::Check;
            case Attached: return Action::VerifiedOnAttach;
            default: return Action::None;
        }
    }
};
