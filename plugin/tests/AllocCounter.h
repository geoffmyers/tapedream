// Test-binary-only: counts calls to the global operator new made by the thread that armed it.
#pragma once

namespace tdtest {

void armAllocCounter();             // start counting this thread's allocations
long disarmAllocCounter();          // stop; returns how many allocations this thread made while armed

}  // namespace tdtest
