// Dumps toNormalised/fromNormalised of every parameter at 7 sample points each as JSON, so the JS twin in
// web/src/generated/params.js can be tested against the C++ values (web/test/params.test.js).
//   tapedream-dump-param-curves > web/test/fixtures/param-curves.json
#include <cstdio>

#include "generated/params.h"

int main() {
    std::printf("[\n");
    bool first = true;
    for (int i = 0; i < td::kNumParams; ++i) {
        const auto id = static_cast<td::ParamId>(i);
        const td::ParamInfo& p = td::kParamInfo[i];
        // 7 points per parameter (882 in all, well over 50) across the range (and a little outside, to exercise clamping).
        for (int k = 0; k < 7; ++k) {
            const double t = -0.02 + 1.04 * k / 6.0;
            const float plain = static_cast<float>(p.min + t * (static_cast<double>(p.max) - p.min));
            const float norm = static_cast<float>(t);
            std::printf("%s  {\"index\":%d,\"id\":\"%s\",\"plain\":%.9g,\"norm\":%.9g,\"toNormalised\":%.9g,"
                        "\"fromNormalised\":%.9g,\"clampPlain\":%.9g}",
                        first ? "" : ",\n", i, p.id, plain, norm, td::toNormalised(id, plain),
                        td::fromNormalised(id, norm), td::clampPlain(id, plain));
            first = false;
        }
    }
    std::printf("\n]\n");
    return 0;
}
