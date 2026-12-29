/*
 * A guest longjmp has to take the host back too [NOBK].
 *
 * The lifted setjmp and longjmp are plain functions: longjmp puts the guest's
 * registers back and then returns to ITS caller, on the host's stack, which
 * runs on with the registers of another frame. Afrika's Lua throws every
 * script error that way: luaD_throw ran on, found no handler and ended the
 * game ("lua_pcall" should have caught it).
 *
 * tools/lift_inserts.py writes these two in place of the calls: the host's
 * setjmp in the frame of the guest's caller, the host's longjmp to it.
 */
#ifndef PPU_GUEST_JUMP_H
#define PPU_GUEST_JUMP_H

#include <setjmp.h>
#include "ppu_recomp.h"

extern "C" jmp_buf* nobk_jump_arm(ppu_context* ctx, uint32_t guest_buf); /* a place for the host's side of this buffer */
extern "C" void     nobk_jump_landed(void);
extern "C" void     nobk_jump_go(ppu_context* ctx, uint32_t guest_buf);  /* returns only when nothing was armed for it */

#define NOBK_SETJMP(ctx, fn) do { \
    const uint32_t _jb = (uint32_t)(ctx)->gpr[3]; \
    fn(ctx); \
    if (setjmp(*nobk_jump_arm((ctx), _jb))) nobk_jump_landed(); \
} while (0)

#define NOBK_LONGJMP(ctx, fn) do { \
    const uint32_t _jb = (uint32_t)(ctx)->gpr[3]; \
    fn(ctx); \
    nobk_jump_go((ctx), _jb); \
} while (0)

#endif
