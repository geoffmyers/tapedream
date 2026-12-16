// Test-binary-only allocation guard: alloc_guard.cpp replaces global operator new/delete with a
// counting version. A ScopedNoAlloc fails the running test if anything allocates in its scope.
#pragma once

namespace tdtest {

long allocationCount();   // total allocations since start

class ScopedNoAlloc {
public:
    ScopedNoAlloc();
    ~ScopedNoAlloc();
    ScopedNoAlloc(const ScopedNoAlloc&) = delete;
    ScopedNoAlloc& operator=(const ScopedNoAlloc&) = delete;
    long allocations() const;   // allocations since construction

private:
    long start_;
};

}  // namespace tdtest
