#include "generated/params.h"

namespace td {

int findParam(std::string_view id) {
    for (int i = 0; i < kNumParams; ++i)
        if (id == kParamInfo[i].id) return i;
    return -1;
}

}  // namespace td
