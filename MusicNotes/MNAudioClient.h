#ifndef MN_AUDIO_CLIENT_H
#define MN_AUDIO_CLIENT_H

#include "../AudioSnapshotServer2/MSHFProtocol.h"

#define MN_MSH2_PORT 44333
#define MN_MSH2_HEADER_SIZE 32
#define MN_MSH2_FEATURE_PREFIX_SIZE 28
#define MN_MSH2_SPECTRUM_COUNT 64
#define MN_MSH2_STALE_SECONDS 1.5

static CFSocketRef gMSH2Socket = NULL;
static BOOL gMSH2Wanted = NO;      // poll/watchdog want a subscription
static BOOL gMSH2Subscribed = NO;  // a subscription is currently held
static uint64_t gMSH2Session = 0;  // random client session id
static double gMSH2LastSubscribeTime = 0; // monotonic seconds
static float gMSH2Spectrum[MN_MSH2_SPECTRUM_COUNT];
static float gMSH2RMS = 0;
static float gMSH2SampleRate = 0;
static double gMSH2Delta = 0;
static BOOL gMSH2LoggedFirstFrame = NO;
static uint64_t gMSH2RequestSequence = 0;
static uint64_t gMSH2ServerInstance = 0;
static uint64_t gMSH2FrameSequence = 0;
static uint64_t gMSH2StreamEpoch = 0;
static uint32_t gMSH2Status = MSHFFeatureStatusSilence;
static double gMSH2LastFrameTime = 0; // monotonic seconds

static double MNMSH2Now(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (double)ts.tv_sec + (double)ts.tv_nsec / 1.0e9;
}

static void MNMSH2ResetFrames(void) {
    memset(gMSH2Spectrum, 0, sizeof(gMSH2Spectrum));
    gMSH2RMS = 0;
    gMSH2SampleRate = 0;
    gMSH2Delta = 0;
    gMSH2LastFrameTime = 0;
    gMSH2ServerInstance = 0;
    gMSH2FrameSequence = 0;
    gMSH2StreamEpoch = 0;
    gMSH2Status = MSHFFeatureStatusSilence;
    gMSH2LoggedFirstFrame = NO;
}

static void MNMSH2WriteU16(uint8_t *b, uint16_t v) { b[0] = (uint8_t)v; b[1] = (uint8_t)(v >> 8); }
static void MNMSH2WriteU32(uint8_t *b, uint32_t v) {
    b[0] = (uint8_t)v; b[1] = (uint8_t)(v >> 8); b[2] = (uint8_t)(v >> 16); b[3] = (uint8_t)(v >> 24);
}
static void MNMSH2WriteU64(uint8_t *b, uint64_t v) {
    MNMSH2WriteU32(b, (uint32_t)v); MNMSH2WriteU32(b + 4, (uint32_t)(v >> 32));
}
static uint16_t MNMSH2ReadU16(const uint8_t *b) { return (uint16_t)b[0] | ((uint16_t)b[1] << 8); }
static uint32_t MNMSH2ReadU32(const uint8_t *b) {
    return (uint32_t)b[0] | ((uint32_t)b[1] << 8) | ((uint32_t)b[2] << 16) | ((uint32_t)b[3] << 24);
}
static uint64_t MNMSH2ReadU64(const uint8_t *b) {
    return (uint64_t)MNMSH2ReadU32(b) | ((uint64_t)MNMSH2ReadU32(b + 4) << 32);
}
static float MNMSH2ReadF32(const uint8_t *b) {
    uint32_t bits = MNMSH2ReadU32(b);
    float v; memcpy(&v, &bits, sizeof(v)); return v;
}

static void MNMSH2SendPacket(uint16_t type, const uint8_t *payload, uint16_t payloadLen) {
    if (!gMSH2Socket || payloadLen > 8 || (payloadLen && !payload)) return;
    CFSocketNativeHandle fd = CFSocketGetNative(gMSH2Socket);
    if (fd < 0) return;
    uint8_t pkt[MN_MSH2_HEADER_SIZE + 8];
    memcpy(pkt, "MSH2", 4);
    MNMSH2WriteU16(pkt + 4, type);
    MNMSH2WriteU16(pkt + 6, payloadLen);
    MNMSH2WriteU64(pkt + 8, gMSH2Session);
    // Subscribe with instance 0 so a restarted server can accept the lease.
    // Unsubscribe must identify the instance that supplied our frames.
    MNMSH2WriteU64(pkt + 16, type == MSHFMessageTypeUnsubscribe ? gMSH2ServerInstance : 0);
    MNMSH2WriteU64(pkt + 24, ++gMSH2RequestSequence);
    if (payloadLen > 0 && payload) memcpy(pkt + MN_MSH2_HEADER_SIZE, payload, payloadLen);
    struct sockaddr_in addr;
    memset(&addr, 0, sizeof(addr));
    addr.sin_len = sizeof(addr);
    addr.sin_family = AF_INET;
    addr.sin_port = htons(MN_MSH2_PORT);
    addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    (void)sendto(fd, pkt, MN_MSH2_HEADER_SIZE + payloadLen, 0,
                 (struct sockaddr *)&addr, (socklen_t)sizeof(addr));
}

static void MNMSH2SendSubscribe(void) {
    uint8_t payload[8];
    MNMSH2WriteU32(payload, 2);      // featureMask: spectrum only (bit1)
    MNMSH2WriteU16(payload + 4, 60); // service supports 5..60 Hz
    MNMSH2WriteU16(payload + 6, 0); // stop capture immediately after final unsubscribe
    MNMSH2SendPacket(1, payload, 8);
}

static void MNMSH2SendUnsubscribe(void) {
    if (gMSH2ServerInstance) MNMSH2SendPacket(2, NULL, 0);
}

// CFSocket data callback (C function, main run loop thread).
static void MNMSH2SocketCallback(CFSocketRef s, CFSocketCallBackType type,
                                 CFDataRef address, const void *data, void *info) {
    (void)info;
    if (s != gMSH2Socket || type != kCFSocketDataCallBack || !data || !address) return;
    if (CFDataGetLength(address) < (CFIndex)sizeof(struct sockaddr_in)) return;
    struct sockaddr_in sender;
    memcpy(&sender, CFDataGetBytePtr(address), sizeof(sender));
    if (sender.sin_family != AF_INET || sender.sin_port != htons(MN_MSH2_PORT) ||
        sender.sin_addr.s_addr != htonl(INADDR_LOOPBACK)) return;
    CFDataRef pkt = (CFDataRef)data;
    CFIndex len = CFDataGetLength(pkt);
    // Spectrum-only Feature packet: 32 header + 28 prefix + 256 spectrum.
    const CFIndex want = MN_MSH2_HEADER_SIZE + MN_MSH2_FEATURE_PREFIX_SIZE
                       + MN_MSH2_SPECTRUM_COUNT * 4;
    if (len != want) return;
    const uint8_t *b = CFDataGetBytePtr(pkt);
    if (memcmp(b, "MSH2", 4) != 0) return;
    if (MNMSH2ReadU16(b + 4) != 3) return; // type must be Feature
    if (MNMSH2ReadU16(b + 6) != MN_MSH2_FEATURE_PREFIX_SIZE + MN_MSH2_SPECTRUM_COUNT * 4) return;
    if (MNMSH2ReadU64(b + 8) != gMSH2Session) return; // not our subscription
    // Prefix: streamEpoch u64 @0, mask u32 @8, status u32 @12,
    // sampleRate f32 @16, rms f32 @20, peak f32 @24. Spectrum @28.
    const uint8_t *prefix = b + MN_MSH2_HEADER_SIZE;
    if (MNMSH2ReadU32(prefix + 8) != 2) return; // mask must be spectrum-only
    uint64_t instance = MNMSH2ReadU64(b + 16);
    uint64_t sequence = MNMSH2ReadU64(b + 24);
    uint64_t epoch = MNMSH2ReadU64(prefix);
    float sampleRate = MNMSH2ReadF32(prefix + 16);
    if (!instance || !sequence || !epoch || !isfinite(sampleRate) || sampleRate <= 0) return;
    if (instance == gMSH2ServerInstance && sequence <= gMSH2FrameSequence) return;
    // Discard delayed packets from an older stream of the same server.
    if (instance == gMSH2ServerInstance && epoch < gMSH2StreamEpoch) return;
    BOOL changedStream = instance != gMSH2ServerInstance || epoch != gMSH2StreamEpoch;
    gMSH2ServerInstance = instance;
    gMSH2FrameSequence = sequence;
    gMSH2StreamEpoch = epoch;
    gMSH2Status = MNMSH2ReadU32(prefix + 12);
    float rms = MNMSH2ReadF32(prefix + 20);
    const uint8_t *spec = prefix + MN_MSH2_FEATURE_PREFIX_SIZE;
    gMSH2SampleRate = sampleRate;
    double delta = 0;
    for (int i = 0; i < MN_MSH2_SPECTRUM_COUNT; i++) {
        float v = MNMSH2ReadF32(spec + i * 4);
        if (!isfinite(v)) v = 0;
        if (v < 0) v = 0;
        if (v > 1) v = 1;
        float target = (gMSH2Status & MSHFFeatureStatusSilence) ? 0 : v;
        delta += fabs(target - gMSH2Spectrum[i]);
        gMSH2Spectrum[i] = target;
    }
    gMSH2RMS = (isfinite(rms) && rms >= 0 && !(gMSH2Status & MSHFFeatureStatusSilence)) ? fminf(rms, 1) : 0;
    gMSH2Delta = changedStream ? 0 : gMSH2Delta * 0.8 + delta / MN_MSH2_SPECTRUM_COUNT * 0.2;
    gMSH2LastFrameTime = MNMSH2Now();
    if (!gMSH2LoggedFirstFrame) {
        gMSH2LoggedFirstFrame = YES;
        MNWriteLog([NSString stringWithFormat:@"msh2-first-frame rms=%.3f band0=%.2f band32=%.2f",
                    gMSH2RMS, gMSH2Spectrum[0], gMSH2Spectrum[32]]);
    }
}

// 2.0.0: is there a fresh real frame? Stale > 1500 ms -> no.
static BOOL MNMSH2HasFreshFrame(void) {
    if (gMSH2LastFrameTime <= 0) return NO;
    return (MNMSH2Now() - gMSH2LastFrameTime) < MN_MSH2_STALE_SECONDS;
}

static void MNMSH2Start(void) {
    if (gMSH2Socket) return;
    MNMSH2ResetFrames();
    do {
        gMSH2Session = ((uint64_t)arc4random() << 32) | arc4random();
    } while (gMSH2Session == 0);
    gMSH2RequestSequence = 0;
    CFSocketContext ctx;
    memset(&ctx, 0, sizeof(ctx));
    gMSH2Socket = CFSocketCreate(kCFAllocatorDefault, PF_INET, SOCK_DGRAM, IPPROTO_UDP,
                                 kCFSocketDataCallBack, MNMSH2SocketCallback, &ctx);
    if (!gMSH2Socket) {
        MNWriteLog(@"msh2-socket-failed");
        return;
    }
    struct sockaddr_in bindAddr;
    memset(&bindAddr, 0, sizeof(bindAddr));
    bindAddr.sin_len = sizeof(bindAddr);
    bindAddr.sin_family = AF_INET;
    bindAddr.sin_port = htons(0); // any local port
    bindAddr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    // Native bind avoids CFSocketSetAddress's unnecessary listen() on UDP.
    if (bind(CFSocketGetNative(gMSH2Socket), (const struct sockaddr *)&bindAddr,
             sizeof(bindAddr)) != 0) {
        CFSocketInvalidate(gMSH2Socket);
        CFRelease(gMSH2Socket);
        gMSH2Socket = NULL;
        MNWriteLog(@"msh2-bind-failed");
        return;
    }
    CFRunLoopSourceRef src = CFSocketCreateRunLoopSource(kCFAllocatorDefault, gMSH2Socket, 0);
    if (!src) {
        CFSocketInvalidate(gMSH2Socket);
        CFRelease(gMSH2Socket);
        gMSH2Socket = NULL;
        MNWriteLog(@"msh2-runloop-failed");
        return;
    }
    CFRunLoopAddSource(CFRunLoopGetMain(), src, kCFRunLoopCommonModes);
    CFRelease(src);
    MNMSH2SendSubscribe();
    gMSH2Subscribed = YES;
    gMSH2LastSubscribeTime = MNMSH2Now();
    MNWriteLog(@"msh2-subscribed");
}

static void MNMSH2Stop(void) {
    if (gMSH2Socket) {
        if (gMSH2Subscribed) MNMSH2SendUnsubscribe();
        CFSocketInvalidate(gMSH2Socket);
        CFRelease(gMSH2Socket);
        gMSH2Socket = NULL;
    }
    gMSH2Subscribed = NO;
    MNMSH2ResetFrames();
}

// Called from poll:/watchdog: (un)subscribe as play state and
// visibility change. Idempotent. The 5 s lease refresh is done
// here too: poll/watchdog call this every 0.5-1 s, so the
// subscribe is re-sent whenever the last one is over 5 s old —
// no extra timer and no reference to MNManager (which is declared
// below this section) is needed.
static void MNMSH2SetWanted(BOOL wanted) {
    if (wanted) {
        if (!gMSH2Socket) {
            gMSH2Wanted = YES;
            MNMSH2Start();
        } else if (MNMSH2Now() - gMSH2LastSubscribeTime >= 5.0) {
            MNMSH2SendSubscribe();
            gMSH2LastSubscribeTime = MNMSH2Now();
        }
    } else if (gMSH2Socket || gMSH2Wanted) {
        gMSH2Wanted = NO;
        MNMSH2Stop();
    }
}


#endif
