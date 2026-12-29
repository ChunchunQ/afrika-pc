/*
 * ps3recomp - cellPamf HLE
 *
 * PAMF (PlayStation AV Media File) container parser. PAMF files contain
 * multiplexed H.264/MPEG2 video and AAC/ATRAC3+ audio streams used
 * for PS3 game cutscenes and FMVs.
 */

#ifndef PS3RECOMP_CELL_PAMF_H
#define PS3RECOMP_CELL_PAMF_H

#include "ps3emu/ps3types.h"
#include "ps3emu/error_codes.h"

#ifdef __cplusplus
extern "C" {
#endif

/* ---------------------------------------------------------------------------
 * Error codes
 * -----------------------------------------------------------------------*/
#define CELL_PAMF_ERROR_STREAM_NOT_FOUND     0x80610501
#define CELL_PAMF_ERROR_INVALID_PAMF         0x80610502
#define CELL_PAMF_ERROR_INVALID_ARG          0x80610503
#define CELL_PAMF_ERROR_UNKNOWN_TYPE         0x80610504
#define CELL_PAMF_ERROR_UNSUPPORTED_VERSION  0x80610505
#define CELL_PAMF_ERROR_UNKNOWN_STREAM       0x80610506
#define CELL_PAMF_ERROR_EP_NOT_FOUND         0x80610507

/* ---------------------------------------------------------------------------
 * Stream types
 * -----------------------------------------------------------------------*/
#define CELL_PAMF_STREAM_TYPE_AVC            0   /* H.264/AVC video */
#define CELL_PAMF_STREAM_TYPE_M2V            1   /* MPEG-2 video */
#define CELL_PAMF_STREAM_TYPE_ATRAC3PLUS     2   /* ATRAC3plus audio */
#define CELL_PAMF_STREAM_TYPE_PAMF_LPCM      3   /* LPCM audio */
#define CELL_PAMF_STREAM_TYPE_AC3            4   /* AC3 audio */
#define CELL_PAMF_STREAM_TYPE_USER_DATA      5   /* User data */

#define CELL_PAMF_STREAM_TYPE_VIDEO          20  /* any video stream */
#define CELL_PAMF_STREAM_TYPE_AUDIO          21  /* any audio stream */
#define CELL_PAMF_STREAM_TYPE_UNK            22

/* Codec type constants: the first byte of a stream's header */
#define CELL_PAMF_CODEC_TYPE_AVC             0x1B
#define CELL_PAMF_CODEC_TYPE_M2V             0x02
#define CELL_PAMF_CODEC_TYPE_ATRAC3PLUS      0xDC
#define CELL_PAMF_CODEC_TYPE_LPCM            0x80
#define CELL_PAMF_CODEC_TYPE_AC3             0x81
#define CELL_PAMF_CODEC_TYPE_USER_DATA       0xDD

/* ---------------------------------------------------------------------------
 * PAMF header magic
 * -----------------------------------------------------------------------*/
#define CELL_PAMF_MAGIC         0x50414D46   /* "PAMF" */

/* ---------------------------------------------------------------------------
 * Types
 * -----------------------------------------------------------------------*/

typedef struct CellPamfReader CellPamfReader;      /* the title's; only its address is used */

/* What GetStreamInfo writes, by offset (big-endian):
 *   AVC   0x20 bytes: +0 profileIdc, +1 levelIdc, +2 frameMbsOnlyFlag, +3 videoSignalInfoFlag, +4 frameRateInfo, +5 aspectRatioIdc,
 *         +6 u16 sarWidth, +8 sarHeight, +0xA horizontalSize, +0xC verticalSize, +0xE..+0x14 crop left, right, top, bottom,
 *         +0x16 videoFormat, +0x17 videoFullRangeFlag, +0x18 colour primaries, +0x19 transfer, +0x1A matrix
 *   M2V   0x18 bytes: +0 profileAndLevelIndication (1 MP@ML, 3 MP@HL), +1 progressiveSequence, +2 videoSignalInfoFlag, +3 frameRateInfo,
 *         +4 aspectRatioIdc, +6 u16 sarWidth, +8 sarHeight, +0xA horizontalSize, +0xC verticalSize, +0xE, +0x10 the ones to show,
 *         +0x12 videoFormat, +0x13 videoFullRangeFlag, +0x14 colour primaries, +0x15 transfer, +0x16 matrix
 *   audio 8 bytes: +0 u32 samplingFrequency (1: 48 kHz), +4 u8 numberOfChannels, LPCM +6 u16 bitsPerSample (1: 16, 3: 24)
 * frameRateInfo: 1 23.976, 2 24, 3 25, 4 29.97, 5 30, 6 50, 7 59.94. */

s32 cellPamfGetHeaderSize(const void* pamf, u64 fileSize, void* size);
s32 cellPamfGetHeaderSize2(const void* pamf, u64 fileSize, u32 attribute, void* size);
s32 cellPamfGetStreamOffsetAndSize(const void* pamf, u64 fileSize, void* offset, void* size);
s32 cellPamfVerify(const void* pamf, u64 fileSize);

s32 cellPamfReaderInitialize(CellPamfReader* reader, const void* pamf, u64 fileSize, u32 attribute);
s32 cellPamfReaderGetPresentationStartTime(CellPamfReader* reader, void* timeStamp);
s32 cellPamfReaderGetPresentationEndTime(CellPamfReader* reader, void* timeStamp);
u32 cellPamfReaderGetMuxRateBound(CellPamfReader* reader);

s32 cellPamfReaderGetNumberOfStreams(CellPamfReader* reader);
s32 cellPamfReaderGetNumberOfSpecificStreams(CellPamfReader* reader, u32 streamType);
s32 cellPamfReaderSetStreamWithIndex(CellPamfReader* reader, u32 streamIndex);
s32 cellPamfReaderSetStreamWithTypeAndChannel(CellPamfReader* reader, u32 streamType, u32 ch);
s32 cellPamfReaderSetStreamWithTypeAndIndex(CellPamfReader* reader, u32 streamType, u32 streamIndex);
s32 cellPamfReaderGetStreamIndex(CellPamfReader* reader);
s32 cellPamfReaderGetStreamTypeAndChannel(CellPamfReader* reader, void* streamType, void* ch);
s32 cellPamfReaderGetEsFilterId(CellPamfReader* reader, void* esFilterId);
s32 cellPamfReaderGetStreamInfo(CellPamfReader* reader, void* info, u32 infoSize);
s32 cellPamfStreamTypeToEsFilterId(u32 streamType, u32 ch, void* esFilterId);

s32 cellPamfReaderGetNumberOfEp(CellPamfReader* reader);
s32 cellPamfReaderGetEpWithIndex(CellPamfReader* reader, u32 epIndex, void* ep);

#ifdef __cplusplus
}
#endif

#endif /* PS3RECOMP_CELL_PAMF_H */
