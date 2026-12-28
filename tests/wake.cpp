#include "../src/QcaBtWake.hpp"
#include <cassert>

int main() {
    using Action = QcaBtWake::Action;
    QcaBtWake old;
    old.willSleep();
    QcaBtWake replacement;
    assert(replacement.poweredOn() == Action::VerifiedOnAttach);
    assert(replacement.poweredOn() == Action::None);
    assert(old.poweredOn() == Action::Check);
    assert(old.poweredOn() == Action::None);
    replacement.willSleep();
    replacement.cancelled();
    assert(replacement.poweredOn() == Action::None);
    for (int i=0; i<1000; ++i) {
        replacement.willSleep();
        replacement.willSleep();
        assert(replacement.poweredOn() == Action::Check);
        assert(replacement.poweredOn() == Action::None);
    }
}
