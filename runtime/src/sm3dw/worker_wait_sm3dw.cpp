// Super Mario 3D World's job workers end each batch in a barrier (f_026B9920): they add up the three per-core
// counters at +0x30 until the sum reaches the job count (virtual call at vtable +0x24), without a pause. On a
// console that costs nothing; on a phone two or three cores spin at full clock next to the threads that draw
// (8% of all CPU time on a Galaxy A32). Same loop, with short sleeps after a few rounds.
// WWHD_WORKER_BACKOFF=0: spin as the game does.
#include "runtime.h"
#include "ppc.h"
#include <atomic>
#include <chrono>
#include <cstdlib>
#include <cstring>
#include <thread>

extern "C" void hook_026B9920(Cpu* c) {
    static const bool backoff = [] { const char* e = getenv("WWHD_WORKER_BACKOFF"); return !e || strcmp(e, "0"); }();
    const uint32_t self = c->r[3], lr = c->lr;
    for (unsigned round = 0;; ++round) {
        std::atomic_thread_fence(std::memory_order_acquire);
        const uint32_t done = ld32(self + 0x30) + ld32(self + 0x34) + ld32(self + 0x38);
        // through the dispatcher every time, like the game: its function entry is also where a guest thread yields
        // its emulated core to one of higher priority
        c->r[3] = self;
        c->lr = 0x026B9988u;
        c->pc = ld32(ld32(self) + 0x24);
        ppc_dispatch(c);
        if (done >= c->r[3]) break;
        if (backoff && round >= 64) std::this_thread::sleep_for(std::chrono::microseconds(50));
    }
    c->lr = lr;
    c->r[3] = 1;
}
