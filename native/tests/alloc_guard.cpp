#include "alloc_guard.h"

#include <doctest/doctest.h>

#include <cstdlib>
#include <new>

namespace {
long g_allocs = 0;
int g_guardDepth = 0;
long g_violations = 0;

void* doAlloc(std::size_t n) {
    ++g_allocs;
    if (g_guardDepth > 0) ++g_violations;
    void* p = std::malloc(n ? n : 1);
    if (!p) throw std::bad_alloc();
    return p;
}

void* doAlignedAlloc(std::size_t n, std::size_t align) {
    ++g_allocs;
    if (g_guardDepth > 0) ++g_violations;
    if (align < sizeof(void*)) align = sizeof(void*);
    const std::size_t rounded = ((n ? n : 1) + align - 1) / align * align;
    void* p = std::aligned_alloc(align, rounded);
    if (!p) throw std::bad_alloc();
    return p;
}
}  // namespace

void* operator new(std::size_t n) { return doAlloc(n); }
void* operator new[](std::size_t n) { return doAlloc(n); }
void* operator new(std::size_t n, const std::nothrow_t&) noexcept {
    try { return doAlloc(n); } catch (...) { return nullptr; }
}
void* operator new[](std::size_t n, const std::nothrow_t&) noexcept {
    try { return doAlloc(n); } catch (...) { return nullptr; }
}
void* operator new(std::size_t n, std::align_val_t a) { return doAlignedAlloc(n, static_cast<std::size_t>(a)); }
void* operator new[](std::size_t n, std::align_val_t a) { return doAlignedAlloc(n, static_cast<std::size_t>(a)); }

void operator delete(void* p) noexcept { std::free(p); }
void operator delete[](void* p) noexcept { std::free(p); }
void operator delete(void* p, std::size_t) noexcept { std::free(p); }
void operator delete[](void* p, std::size_t) noexcept { std::free(p); }
void operator delete(void* p, std::align_val_t) noexcept { std::free(p); }
void operator delete[](void* p, std::align_val_t) noexcept { std::free(p); }
void operator delete(void* p, std::size_t, std::align_val_t) noexcept { std::free(p); }
void operator delete[](void* p, std::size_t, std::align_val_t) noexcept { std::free(p); }

namespace tdtest {

long allocationCount() { return g_allocs; }

ScopedNoAlloc::ScopedNoAlloc() : start_(g_allocs) {
    g_violations = 0;
    ++g_guardDepth;
}

long ScopedNoAlloc::allocations() const { return g_allocs - start_; }

ScopedNoAlloc::~ScopedNoAlloc() {
    --g_guardDepth;
    const long v = g_violations;
    g_violations = 0;
    CHECK_MESSAGE(v == 0, "allocations inside ScopedNoAlloc: ", v);
}

}  // namespace tdtest
