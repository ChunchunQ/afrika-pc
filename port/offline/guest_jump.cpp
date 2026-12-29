// The host's side of a guest setjmp / longjmp (runtime/ppu/ppu_guest_jump.h).
#include "ppu_guest_jump.h"

#include <cstdio>
#include <memory>
#include <vector>

extern "C" int *ps3_ppu_dispatch_depth_slot(void);                  // ppu_loader.cpp: how deep the indirect calls are, on this thread
extern "C" PPU_THREAD_LOCAL void (*g_trampoline_fn)(void *);

namespace {
struct Armed {
    uint32_t buf;
    uint64_t sp;                                                    // of the frame that called setjmp
    int depth;
    jmp_buf host;
};
thread_local std::vector<std::unique_ptr<Armed>> armed;             // the innermost last
thread_local int landed_depth;
}  // namespace

extern "C" jmp_buf *nobk_jump_arm(ppu_context *ctx, uint32_t guest_buf) {
    const uint64_t sp = ctx->gpr[1];
    while (!armed.empty() && (armed.back()->sp < sp || (armed.back()->sp == sp && armed.back()->buf == guest_buf))) armed.pop_back();   // their frames have returned
    armed.push_back(std::make_unique<Armed>());
    Armed &a = *armed.back();
    a.buf = guest_buf; a.sp = sp; a.depth = *ps3_ppu_dispatch_depth_slot();
    return &a.host;
}

extern "C" void nobk_jump_landed(void) {
    *ps3_ppu_dispatch_depth_slot() = landed_depth;
    g_trampoline_fn = nullptr;
}

extern "C" void nobk_jump_go(ppu_context *ctx, uint32_t guest_buf) {
    for (size_t i = armed.size(); i--;)
        if (armed[i]->buf == guest_buf && armed[i]->sp == ctx->gpr[1]) {   // the lifted longjmp has put the stack pointer back already
            landed_depth = armed[i]->depth;
            longjmp(armed[i]->host, 1);                             // the entry stays: the same buffer may be jumped to again
        }
    std::fprintf(stderr, "[jump] a guest longjmp to %08X that no setjmp of this thread is waiting for\n", guest_buf);
}
