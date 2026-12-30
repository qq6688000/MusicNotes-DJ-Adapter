#ifndef MN_APP_AUDIO_CLIENT_H
#define MN_APP_AUDIO_CLIENT_H
#include "../Shared/MNAppProtocol.h"

static CFSocketRef gMNAppSocket = NULL;
static MNAppFrame gMNAppFrame, gMNAppStatusFrame;
static uint64_t gMNAppReceived = 0, gMNAppAudioReceived = 0;
static double gMNAppDelta = 0;
static double gMNAppLastAudio = 0;
static double gMNAppLastStatus = 0;
static uint64_t gMNAppStatusInstance = 0;
static uint64_t gMNAppStatusSequence = 0;
static uint32_t gMNAppStatus = 0;
static char gMNAppProcess[64];
// Source arbitration: active audio keeps its slot briefly while other apps
// announce idle hooks. This prevents an idle YouTube process erasing music.
static BOOL MNAppHasFreshAudio(void) {
    return gMNAppLastAudio > 0 && MNMSH2Now() - gMNAppLastAudio < 0.40;
}
static BOOL MNAppHasRecentStatus(void) {
    return gMNAppLastStatus > 0 && MNMSH2Now() - gMNAppLastStatus < 2.5;
}
static void MNAppAudioCallback(CFSocketRef socket, CFSocketCallBackType type,
                               CFDataRef address, const void *data, void *info) {
    (void)info;
    if (socket != gMNAppSocket || type != kCFSocketDataCallBack || !data || !address ||
        CFDataGetLength(address) < (CFIndex)sizeof(struct sockaddr_in)) return;
    struct sockaddr_in sender;
    memcpy(&sender, CFDataGetBytePtr(address), sizeof(sender));
    if (sender.sin_family != AF_INET || sender.sin_addr.s_addr != htonl(INADDR_LOOPBACK)) return;
    CFDataRef packet = (CFDataRef)data;
    MNAppFrame frame;
    if (!MNAppDecode(CFDataGetBytePtr(packet), (size_t)CFDataGetLength(packet), &frame)) return;
    // ACK is a listener lease, never raw PCM or a privileged command.
    uint8_t ack[MN_APP_ACK_SIZE];
    MNAppEncodeAck(ack, frame.instance, frame.sequence);
    sendto(CFSocketGetNative(socket), ack, sizeof(ack), 0,
            (struct sockaddr *)&sender, sizeof(sender));
    BOOL active = (frame.status & MN_APP_STATUS_ACTIVE) != 0;
    if (MNAppHasFreshAudio() && frame.instance != gMNAppFrame.instance) return;
    if (frame.instance == gMNAppStatusInstance && frame.sequence <= gMNAppStatusSequence) return;
    gMNAppStatusInstance = frame.instance;
    gMNAppStatusSequence = frame.sequence;
    gMNAppLastStatus = MNMSH2Now();
    gMNAppStatus = frame.status;
    gMNAppStatusFrame = frame;
    ++gMNAppReceived;
    memcpy(gMNAppProcess, frame.process, sizeof(gMNAppProcess));
    if (!active) {
        if (frame.instance == gMNAppFrame.instance) gMNAppLastAudio = 0;
        return;
    }
    BOOL changed = gMNAppFrame.instance != frame.instance;
    // A fresh network packet must contain a new PCM quantum to renew audio.
    if (!changed && frame.pcmSequence == gMNAppFrame.pcmSequence) return;
    double delta = 0;
    if (!changed)
        for (unsigned i = 0; i < MN_APP_BANDS; ++i)
            delta += fabs(frame.spectrum[i] - gMNAppFrame.spectrum[i]);
    gMNAppDelta = changed ? 0 : gMNAppDelta * 0.8 + delta / MN_APP_BANDS * 0.2;
    ++gMNAppAudioReceived;
    gMNAppFrame = frame;
    gMNAppLastAudio = MNMSH2Now();
    if (changed) MNWriteLog([NSString stringWithFormat:@"app-pcm-connected process=%s pid=%u method=%u rate=%.0f",
                            frame.process, frame.pid, frame.method, frame.sampleRate]);
}

static void MNAppSetListening(BOOL enabled) {
    if (enabled && !gMNAppSocket) {
        CFSocketContext context = {0, NULL, NULL, NULL, NULL};
        CFSocketRef socket = CFSocketCreate(kCFAllocatorDefault, PF_INET, SOCK_DGRAM, IPPROTO_UDP,
                         kCFSocketDataCallBack, MNAppAudioCallback, &context);
        if (!socket) return;
        struct sockaddr_in local;
        memset(&local, 0, sizeof(local));
        local.sin_len = sizeof(local);
        local.sin_family = AF_INET;
        local.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
        local.sin_port = htons(MN_APP_PORT);
        if (bind(CFSocketGetNative(socket), (struct sockaddr *)&local, sizeof(local))) {
            CFSocketInvalidate(socket);
            CFRelease(socket);
            MNWriteLog(@"app-pcm-listen-failed");
            return;
        }
        CFRunLoopSourceRef source = CFSocketCreateRunLoopSource(kCFAllocatorDefault, socket, 0);
        if (!source) { CFSocketInvalidate(socket); CFRelease(socket); return; }
        gMNAppSocket = socket;
        CFRunLoopAddSource(CFRunLoopGetMain(), source, kCFRunLoopCommonModes);
        CFRelease(source);
        MNWriteLog(@"app-pcm-listening port=44334 version=2.3.6");
    } else if (!enabled && gMNAppSocket) {
        CFSocketInvalidate(gMNAppSocket);
        CFRelease(gMNAppSocket);
        gMNAppSocket = NULL;
        memset(&gMNAppFrame, 0, sizeof(gMNAppFrame));
        memset(&gMNAppStatusFrame, 0, sizeof(gMNAppStatusFrame));
        gMNAppReceived = gMNAppAudioReceived = 0;
        gMNAppDelta = 0;
        gMNAppLastAudio = gMNAppLastStatus = 0;
        gMNAppStatusSequence = gMNAppStatusInstance = 0;
        memset(gMNAppProcess, 0, sizeof(gMNAppProcess));
    }
}
#endif
