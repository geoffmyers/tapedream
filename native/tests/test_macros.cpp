#include <doctest/doctest.h>

#include <cmath>
#include <vector>

#include "macros.h"
#include "tapedream/engine.h"

using namespace td;

namespace {

void defaults(float* raw) {
    for (int i = 0; i < kNumParams; ++i) raw[i] = kParamInfo[i].def;
}
float& at(float* raw, ParamId id) { return raw[static_cast<int>(id)]; }

}  // namespace

TEST_CASE("age_curve_values") {
    CHECK(ageCurve(0.0f) == 0.0f);
    CHECK(ageCurve(0.25f) == doctest::Approx(0.15625f));
    CHECK(ageCurve(0.5f) == doctest::Approx(0.5f));
    CHECK(ageCurve(1.0f) == doctest::Approx(1.0f));
}

TEST_CASE("age_scales_only_flagged") {
    float raw[kNumParams];
    defaults(raw);
    at(raw, ParamId::age) = 0.5f;
    at(raw, ParamId::hiss) = 0.8f;
    EffectiveParams eff;
    computeEffective(raw, 0.0f, eff);
    CHECK(eff.values[static_cast<int>(ParamId::cutoff)] == at(raw, ParamId::cutoff));
    CHECK(eff.values[static_cast<int>(ParamId::hiss)] == doctest::Approx(0.4f));
    at(raw, ParamId::age) = 0.0f;
    computeEffective(raw, 0.0f, eff);
    CHECK(eff.values[static_cast<int>(ParamId::hiss)] == 0.0f);
    CHECK(eff.values[static_cast<int>(ParamId::tape_generations)] == 1.0f);
}

TEST_CASE("generations_interpolate") {
    float raw[kNumParams];
    defaults(raw);
    at(raw, ParamId::age) = 0.5f;
    at(raw, ParamId::tape_generations) = 6.0f;
    EffectiveParams eff;
    computeEffective(raw, 0.0f, eff);
    CHECK(eff.values[static_cast<int>(ParamId::tape_generations)] == doctest::Approx(3.5f));
}

TEST_CASE("dream_neutral_at_half") {
    float raw[kNumParams];
    defaults(raw);
    at(raw, ParamId::age) = 1.0f;   // age curve 1: age-flagged values equal raw too
    at(raw, ParamId::dream) = 0.5f;
    at(raw, ParamId::reverb_decay) = 4.0f;
    at(raw, ParamId::echo_feedback) = 0.6f;
    EffectiveParams eff;
    computeEffective(raw, 0.0f, eff);
    int checked = 0;
    for (int i = 0; i < kNumParams; ++i) {
        if (kParamInfo[i].dream == DreamRole::None) continue;
        CHECK_MESSAGE(eff.values[i] == doctest::Approx(raw[i]).epsilon(1e-5), kParamInfo[i].id);
        ++checked;
    }
    CHECK(checked >= 8);
}

TEST_CASE("dream_decay_formula") {
    float raw[kNumParams];
    defaults(raw);
    at(raw, ParamId::reverb_decay) = 4.0f;
    at(raw, ParamId::dream) = 1.0f;
    EffectiveParams eff;
    computeEffective(raw, 0.0f, eff);
    CHECK(eff.values[static_cast<int>(ParamId::reverb_decay)] == doctest::Approx(11.31f).epsilon(0.01 / 11.31));
}

TEST_CASE("dream_mix_scale_feedback_rules") {
    float raw[kNumParams];
    defaults(raw);
    at(raw, ParamId::reverb_mix) = 0.4f;
    at(raw, ParamId::drift) = 0.3f;
    at(raw, ParamId::echo_feedback) = 0.6f;
    EffectiveParams eff;
    at(raw, ParamId::dream) = 1.0f;   // d = 2
    computeEffective(raw, 0.0f, eff);
    CHECK(eff.values[static_cast<int>(ParamId::reverb_mix)] == doctest::Approx(0.8f));
    CHECK(eff.values[static_cast<int>(ParamId::drift)] == doctest::Approx(0.6f));
    CHECK(eff.values[static_cast<int>(ParamId::echo_feedback)] == doctest::Approx(0.6f * 1.25f));
    at(raw, ParamId::dream) = 0.0f;
    computeEffective(raw, 0.0f, eff);
    CHECK(eff.values[static_cast<int>(ParamId::reverb_mix)] == 0.0f);
    CHECK(eff.values[static_cast<int>(ParamId::drift)] == 0.0f);
    CHECK(eff.values[static_cast<int>(ParamId::echo_feedback)] == doctest::Approx(0.45f));
    at(raw, ParamId::dream) = 1.0f;
    at(raw, ParamId::echo_feedback) = 0.95f;
    computeEffective(raw, 0.0f, eff);
    CHECK(eff.values[static_cast<int>(ParamId::echo_feedback)] == doctest::Approx(1.1f));
}

TEST_CASE("modwheel_wow_works_at_age_zero") {
    float raw[kNumParams];
    defaults(raw);
    at(raw, ParamId::age) = 0.0f;
    at(raw, ParamId::modwheel_dest) = 0.0f;   // wow
    EffectiveParams eff;
    computeEffective(raw, 1.0f, eff);
    CHECK(eff.extraWow == 1.0f);
    CHECK(eff.values[static_cast<int>(ParamId::tape_wow)] == 0.0f);
    CHECK(eff.vibratoDepth == 0.0f);
}

TEST_CASE("modwheel_destinations") {
    float raw[kNumParams];
    defaults(raw);
    EffectiveParams eff;
    at(raw, ParamId::modwheel_dest) = 1.0f;
    computeEffective(raw, 0.5f, eff);
    CHECK(eff.vibratoDepth == doctest::Approx(0.25f));
    CHECK(eff.extraWow == 0.0f);
    at(raw, ParamId::modwheel_dest) = 2.0f;
    computeEffective(raw, 1.0f, eff);
    CHECK(eff.cutoffBoostOct == doctest::Approx(3.0f));
    at(raw, ParamId::modwheel_dest) = 3.0f;
    computeEffective(raw, 1.0f, eff);
    CHECK(eff.tremoloDepth == 1.0f);
    at(raw, ParamId::modwheel_dest) = 4.0f;   // dream: 0.5 + 1 * 0.5 = 1
    at(raw, ParamId::reverb_mix) = 0.3f;
    computeEffective(raw, 1.0f, eff);
    CHECK(eff.values[static_cast<int>(ParamId::reverb_mix)] == doctest::Approx(0.6f));
    CHECK(eff.cutoffBoostOct == 0.0f);
}

TEST_CASE("cc83_cc84_cc82_move_params_via_engine") {
    Engine e;
    e.prepare(48000.0, 512);
    std::vector<float> l(4800), r(4800);
    const Event evs[3] = {
        {0, EventType::ControlChange, 0, 83, 127, 0.0f},
        {0, EventType::ControlChange, 0, 84, 0, 0.0f},
        {0, EventType::ControlChange, 0, 82, 0, 0.0f},
    };
    e.process(l.data(), r.data(), 4800, evs, 3);
    CHECK(e.getParam(ParamId::age) == doctest::Approx(1.0f));
    CHECK(e.getParam(ParamId::dream) == 0.0f);
    CHECK(e.getParam(ParamId::tracking) == -1.0f);
    CHECK(e.effective().values[static_cast<int>(ParamId::age)] == doctest::Approx(1.0f));   // smoothed 20 ms, settled
    const Event mid = {0, EventType::ControlChange, 0, 82, 64, 0.0f};
    e.process(l.data(), r.data(), 16, &mid, 1);
    CHECK(e.getParam(ParamId::tracking) == 0.0f);
    const Event top = {0, EventType::ControlChange, 0, 82, 127, 0.0f};
    e.process(l.data(), r.data(), 16, &top, 1);
    CHECK(e.getParam(ParamId::tracking) == doctest::Approx(1.0f));
}

TEST_CASE("cc1_wheel_drives_effective_via_engine") {
    Engine e;
    e.prepare(48000.0, 512);
    e.setParam(ParamId::modwheel_dest, 0.0f);
    std::vector<float> l(4800), r(4800);
    const Event w = {0, EventType::ControlChange, 0, 1, 127, 0.0f};
    e.process(l.data(), r.data(), 4800, &w, 1);
    CHECK(e.effective().extraWow == doctest::Approx(1.0f));
}
