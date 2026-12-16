// Small helpers shared by the native tests.
#pragma once
#include <cmath>
#include <ctime>
#include <vector>

#if defined(__SSE__)
#include <xmmintrin.h>
#endif

namespace tdtest {

// Clears flush-to-zero / denormals-are-zero on the calling thread (x86 MXCSR, arm64 FPCR), so a test can measure
// code without the hardware hiding denormals. Earlier engine tests switch it on for the thread.
inline void clearFlushToZero() {
#if defined(__SSE__)
    _mm_setcsr(_mm_getcsr() & ~0x8040u);
#elif defined(__aarch64__)
    unsigned long long fpcr;
    asm volatile("mrs %0, fpcr" : "=r"(fpcr));
    fpcr &= ~(1ull << 24);
    asm volatile("msr fpcr, %0" : : "r"(fpcr));
#endif
}

// The floating-point exception flags are sticky: clear them, run something, then ask whether it ever used a denormal.
// x86: MXCSR denormal-operand (bit 1) and underflow (bit 4); arm64: FPSR underflow (bit 3) and input-denormal (bit 7).
inline void clearDenormalFlags() {
#if defined(__SSE__)
    _mm_setcsr(_mm_getcsr() & ~0x3Fu);
#elif defined(__aarch64__)
    asm volatile("msr fpsr, xzr");
#endif
}
inline bool denormalFlagsSet() {
#if defined(__SSE__)
    return (_mm_getcsr() & 0x12u) != 0;
#elif defined(__aarch64__)
    unsigned long long fpsr;
    asm volatile("mrs %0, fpsr" : "=r"(fpsr));
    return (fpsr & 0x88ull) != 0;
#else
    return false;
#endif
}

// CPU time of the calling thread in seconds (not wall-clock: a busy host does not move it much).
inline double threadCpuSeconds() {
    timespec ts{};
    clock_gettime(CLOCK_THREAD_CPUTIME_ID, &ts);
    return static_cast<double>(ts.tv_sec) + 1e-9 * static_cast<double>(ts.tv_nsec);
}

inline bool allFinite(const std::vector<float>& v) {
    for (float x : v)
        if (!std::isfinite(x)) return false;
    return true;
}

}  // namespace tdtest
