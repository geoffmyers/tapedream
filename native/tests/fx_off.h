// The synth, tape and modulation tests listen to one stage at a time: the ensemble chorus, echo and
// reverb (on by default) are switched off for them. The effects have their own tests (test_fx.cpp).
#pragma once
#include "tapedream/engine.h"

namespace tdtest {

inline void fxOff(td::Engine& e) {
    e.setParam(td::ParamId::chorus_mode, 0.0f);
    e.setParam(td::ParamId::echo_mix, 0.0f);
    e.setParam(td::ParamId::reverb_mix, 0.0f);
}

}  // namespace tdtest
