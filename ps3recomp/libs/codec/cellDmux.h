/*
 * ps3recomp - cellDmux HLE
 *
 * Splits a PAMF movie's program stream (MPEG-2 PS packs) into the access
 * units of its elementary streams, on a thread of its own as the console does:
 * SetStream returns at once, AU_FOUND comes for each unit, DEMUX_DONE when the
 * buffer may be used again.
 *
 * Every pointer below is a guest address; the structs are the guest's, read
 * and written word by word (cellDmux.c has their layouts).
 */

#ifndef PS3RECOMP_CELL_DMUX_H
#define PS3RECOMP_CELL_DMUX_H

#include "ps3emu/ps3types.h"
#include "ps3emu/error_codes.h"

#ifdef __cplusplus
extern "C" {
#endif

#define CELL_DMUX_ERROR_ARG            0x80610201
#define CELL_DMUX_ERROR_SEQ            0x80610202
#define CELL_DMUX_ERROR_BUSY           0x80610203
#define CELL_DMUX_ERROR_EMPTY          0x80610204
#define CELL_DMUX_ERROR_FATAL          0x80610205

/* Demuxer messages: cbMsg(handle, CellDmuxMsg*, cbArg) */
#define CELL_DMUX_MSG_TYPE_DEMUX_DONE      0
#define CELL_DMUX_MSG_TYPE_FATAL_ERR       1
#define CELL_DMUX_MSG_TYPE_PROG_END_CODE   2
/* Elementary stream messages: cbEsMsg(handle, esHandle, CellDmuxEsMsg*, cbArg) */
#define CELL_DMUX_ES_MSG_TYPE_AU_FOUND     0
#define CELL_DMUX_ES_MSG_TYPE_FLUSH_DONE   1

typedef u32 CellDmuxHandle;
typedef u32 CellDmuxEsHandle;

s32 cellDmuxQueryAttr(const void* type, void* attr);
s32 cellDmuxQueryAttr2(const void* type2, void* attr);
s32 cellDmuxOpen(const void* type, const void* res, const void* cb, void* handle);
s32 cellDmuxOpenEx(const void* type, const void* resEx, const void* cb, void* handle);
s32 cellDmuxOpen2(const void* type2, const void* res2, const void* cb, void* handle);
s32 cellDmuxClose(CellDmuxHandle handle);

s32 cellDmuxSetStream(CellDmuxHandle handle, u32 streamAddr, u32 streamSize, u32 discontinuity, u64 userData);
s32 cellDmuxResetStream(CellDmuxHandle handle);
s32 cellDmuxResetStreamAndWaitDone(CellDmuxHandle handle);

s32 cellDmuxQueryEsAttr(const void* type, const void* esFilterId, const void* esSpecificInfo, void* attr);
s32 cellDmuxQueryEsAttr2(const void* type2, const void* esFilterId, const void* esSpecificInfo, void* attr);
s32 cellDmuxEnableEs(CellDmuxHandle handle, const void* esFilterId, const void* esRes, const void* esCb,
                     const void* esSpecificInfo, void* esHandle);
s32 cellDmuxDisableEs(CellDmuxEsHandle esHandle);
s32 cellDmuxResetEs(CellDmuxEsHandle esHandle);
s32 cellDmuxFlushEs(CellDmuxEsHandle esHandle);

s32 cellDmuxGetAu(CellDmuxEsHandle esHandle, void* auInfo, void* auSpecificInfo);
s32 cellDmuxPeekAu(CellDmuxEsHandle esHandle, void* auInfo, void* auSpecificInfo);
s32 cellDmuxGetAuEx(CellDmuxEsHandle esHandle, void* auInfoEx, void* auSpecificInfo);
s32 cellDmuxPeekAuEx(CellDmuxEsHandle esHandle, void* auInfoEx, void* auSpecificInfo);
s32 cellDmuxReleaseAu(CellDmuxEsHandle esHandle);

#ifdef __cplusplus
}
#endif

#endif /* PS3RECOMP_CELL_DMUX_H */
