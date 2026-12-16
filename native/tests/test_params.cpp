#include <doctest/doctest.h>

#include <cmath>
#include <fstream>
#include <sstream>
#include <string>

#include "generated/params.h"

using namespace td;

TEST_CASE("param table matches lock") {
    std::ifstream in(TD_LOCK_PATH);
    REQUIRE(in.good());
    int lines = 0;
    std::string line;
    while (std::getline(in, line)) {
        if (line.empty()) continue;
        std::istringstream ss(line);
        int index = -1;
        std::string id;
        ss >> index >> id;
        CHECK(index == lines);
        REQUIRE(lines < kNumParams);
        CHECK(id == kParamInfo[lines].id);
        CHECK(findParam(id) == lines);
        ++lines;
    }
    CHECK(lines == kNumParams);
    CHECK(findParam("no_such_param") == -1);
}

TEST_CASE("plain/normalised roundtrip") {
    for (int i = 0; i < kNumParams; ++i) {
        const ParamInfo& p = kParamInfo[i];
        if (p.type != ParamType::Float) continue;
        const ParamId id = static_cast<ParamId>(i);
        for (int k = 0; k <= 10; ++k) {
            const float n = static_cast<float>(k) / 10.0f;
            const float plain = fromNormalised(id, n);
            CHECK_MESSAGE(plain >= p.min, p.id);
            CHECK_MESSAGE(plain <= p.max, p.id);
            CHECK_MESSAGE(toNormalised(id, plain) == doctest::Approx(n).epsilon(1e-5), p.id);
        }
    }
    const ParamId cutoff = static_cast<ParamId>(findParam("cutoff"));
    CHECK(fromNormalised(cutoff, 0.5f) == doctest::Approx(std::sqrt(20.0 * 20000.0)).epsilon(1e-5));
}

TEST_CASE("clampPlain rounds enums") {
    const ParamId wave = static_cast<ParamId>(findParam("osc2_wave"));
    CHECK(clampPlain(wave, 1.6f) == 2.0f);
    CHECK(clampPlain(wave, 9.0f) == 3.0f);
    CHECK(clampPlain(wave, -3.0f) == 0.0f);
    const ParamId octave = static_cast<ParamId>(findParam("osc1_octave"));
    CHECK(clampPlain(octave, -1.4f) == -1.0f);
    const ParamId sync = static_cast<ParamId>(findParam("osc2_sync"));
    CHECK(clampPlain(sync, 0.7f) == 1.0f);
    const ParamId gain = static_cast<ParamId>(findParam("master_gain"));
    CHECK(clampPlain(gain, -3.3f) == -3.3f);
}

TEST_CASE("clampPlain returns the default for NaN") {
    const float nan = std::nanf("");
    for (int i = 0; i < kNumParams; ++i)
        CHECK_MESSAGE(clampPlain(static_cast<ParamId>(i), nan) == kParamInfo[i].def, kParamInfo[i].id);
}

TEST_CASE("every param group has a title") {
    REQUIRE(kNumGroups > 0);
    for (int i = 0; i < kNumParams; ++i) {
        bool found = false;
        for (int g = 0; g < kNumGroups; ++g)
            if (std::string(kParamInfo[i].group) == kGroupInfo[g].id) found = true;
        CHECK_MESSAGE(found, kParamInfo[i].id);
    }
}

TEST_CASE("defaults are in range and enum labels exist") {
    for (int i = 0; i < kNumParams; ++i) {
        const ParamInfo& p = kParamInfo[i];
        CHECK_MESSAGE(p.def >= p.min, p.id);
        CHECK_MESSAGE(p.def <= p.max, p.id);
        if (p.type == ParamType::Enum) {
            REQUIRE(p.numValues > 0);
            CHECK_MESSAGE(static_cast<int>(p.max) == p.numValues - 1, p.id);
            CHECK_MESSAGE(p.values[static_cast<int>(p.def)] != nullptr, p.id);
        }
    }
}
