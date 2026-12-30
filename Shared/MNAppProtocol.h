#ifndef MN_APP_PROTOCOL_H
#define MN_APP_PROTOCOL_H

#include "../AudioSnapshotServer2/MSHFProtocol.h"
#include <math.h>

#define MN_APP_PORT 44334
#define MN_APP_BANDS 64
#define MN_APP_HEADER 168
#define MN_APP_PACKET (MN_APP_HEADER + MN_APP_BANDS * 4)
#define MN_APP_VERSION 2
#define MN_APP_STATUS_ACTIVE 1u
#define MN_APP_STATUS_HOOKS_READY 2u
#define MN_APP_ACK_SIZE 20

typedef struct {
    uint64_t instance;
    uint64_t sequence;
    uint32_t status;
    uint32_t pid;
    float sampleRate;
    float rms;
    float peak;
    uint32_t method;
    char process[64];
    uint64_t callbacks, pcmFrames, dropped, pcmSequence;
    uint32_t units, contexts, queues, converters, hookMask, formatMisses;
    float spectrum[MN_APP_BANDS];
} MNAppFrame;

static inline void MNAppEncode(uint8_t *bytes, const MNAppFrame *frame) {
    memset(bytes, 0, MN_APP_PACKET);
    memcpy(bytes, "MNA3", 4);
    MSHFWriteU16(bytes + 4, MN_APP_VERSION);
    MSHFWriteU16(bytes + 6, MN_APP_PACKET);
    MSHFWriteU64(bytes + 8, frame->instance);
    MSHFWriteU64(bytes + 16, frame->sequence);
    MSHFWriteU32(bytes + 24, frame->status);
    MSHFWriteU32(bytes + 28, frame->pid);
    MSHFWriteF32(bytes + 32, frame->sampleRate);
    MSHFWriteF32(bytes + 36, frame->rms);
    MSHFWriteF32(bytes + 40, frame->peak);
    MSHFWriteU32(bytes + 44, frame->method);
    memcpy(bytes + 48, frame->process, 63);
    MSHFWriteU64(bytes + 112, frame->callbacks);
    MSHFWriteU64(bytes + 120, frame->pcmFrames);
    MSHFWriteU64(bytes + 128, frame->dropped);
    MSHFWriteU32(bytes + 136, frame->units);
    MSHFWriteU32(bytes + 140, frame->contexts);
    MSHFWriteU32(bytes + 144, frame->queues);
    MSHFWriteU32(bytes + 148, frame->converters);
    MSHFWriteU32(bytes + 152, frame->hookMask);
    MSHFWriteU32(bytes + 156, frame->formatMisses);
    MSHFWriteU64(bytes + 160, frame->pcmSequence);
    for (unsigned i = 0; i < MN_APP_BANDS; ++i)
        MSHFWriteF32(bytes + MN_APP_HEADER + i * 4, frame->spectrum[i]);
}

static inline bool MNAppDecode(const uint8_t *bytes, size_t length, MNAppFrame *frame) {
    if (!bytes || !frame || length != MN_APP_PACKET || memcmp(bytes, "MNA3", 4) ||
        MSHFReadU16(bytes + 4) != MN_APP_VERSION ||
        MSHFReadU16(bytes + 6) != MN_APP_PACKET) return false;
    MNAppFrame decoded;
    memset(&decoded, 0, sizeof(decoded));
    decoded.instance = MSHFReadU64(bytes + 8);
    decoded.sequence = MSHFReadU64(bytes + 16);
    decoded.status = MSHFReadU32(bytes + 24);
    decoded.pid = MSHFReadU32(bytes + 28);
    decoded.sampleRate = MSHFReadF32(bytes + 32);
    decoded.rms = MSHFReadF32(bytes + 36);
    decoded.peak = MSHFReadF32(bytes + 40);
    decoded.method = MSHFReadU32(bytes + 44);
    if (!decoded.instance || !decoded.sequence || !decoded.pid ||
        (decoded.status & ~(MN_APP_STATUS_ACTIVE | MN_APP_STATUS_HOOKS_READY))) return false;
    if ((decoded.status & MN_APP_STATUS_ACTIVE) &&
        (!isfinite(decoded.sampleRate) || decoded.sampleRate < 8000 || decoded.sampleRate > 384000 ||
         !isfinite(decoded.rms) || decoded.rms < 0 || decoded.rms > 1 ||
         !isfinite(decoded.peak) || decoded.peak < 0 || decoded.peak > 1)) return false;
    memcpy(decoded.process, bytes + 48, 63);
    decoded.callbacks = MSHFReadU64(bytes + 112);
    decoded.pcmFrames = MSHFReadU64(bytes + 120);
    decoded.dropped = MSHFReadU64(bytes + 128);
    decoded.units = MSHFReadU32(bytes + 136);
    decoded.contexts = MSHFReadU32(bytes + 140);
    decoded.queues = MSHFReadU32(bytes + 144);
    decoded.converters = MSHFReadU32(bytes + 148);
    decoded.hookMask = MSHFReadU32(bytes + 152);
    decoded.formatMisses = MSHFReadU32(bytes + 156);
    decoded.pcmSequence = MSHFReadU64(bytes + 160);
    for (unsigned i = 0; i < MN_APP_BANDS; ++i) {
        float value = MSHFReadF32(bytes + MN_APP_HEADER + i * 4);
        if (!isfinite(value)) return false;
        decoded.spectrum[i] = fminf(fmaxf(value, 0), 1);
    }
    *frame = decoded;
    return true;
}

static inline void MNAppEncodeAck(uint8_t *bytes, uint64_t instance, uint64_t sequence) {
    memcpy(bytes, "MNAK", 4);
    MSHFWriteU64(bytes + 4, instance);
    MSHFWriteU64(bytes + 12, sequence);
}

#endif
