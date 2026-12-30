#include "../AudioSnapshotServer2/RequestPolicy.h"
#include "MNAudioResponse.h"

static int failures = 0;
#define CHECK(condition, label) do { \
    if (!(condition)) { fprintf(stderr, "FAIL: %s\n", label); ++failures; } \
    else { printf("PASS: %s\n", label); } \
} while (0)

static void PumpRunLoop() {
    for (int i = 0; i < 3; ++i)
        CFRunLoopRunInMode(kCFRunLoopDefaultMode, 0.01, false);
}

int main() { @autoreleasepool {
    int server = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    struct sockaddr_in address = {};
    address.sin_family = AF_INET;
    address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    address.sin_port = htons(MN_MSH2_PORT);
    if (bind(server, (struct sockaddr *)&address, sizeof(address)) != 0) {
        perror("test server bind"); return 2;
    }
    struct timeval timeout = {1, 0};
    setsockopt(server, SOL_SOCKET, SO_RCVTIMEO, &timeout, sizeof(timeout));
    MNMSH2Start();
    uint8_t request[1024] = {};
    struct sockaddr_in client = {};
    socklen_t clientLength = sizeof(client);
    ssize_t length = recvfrom(server, request, sizeof(request), 0,
                              (struct sockaddr *)&client, &clientLength);
    MSHFPacketHeader header = {};
    bool decoded = length > 0 && MSHFDecodeHeader(request, length, &header);
    CHECK(decoded, "subscription is a valid MSH2 packet");
    CHECK(decoded && MSHFRequestPolicy::Classify(header, 123) ==
          MSHFRequestPolicy::Action::Subscribe, "server accepts subscription request sequence");
    CHECK(decoded && (MSHFReadU16(request + 38) == 0 || MSHFReadU16(request + 38) == 10),
          "subscription uses a grace value accepted by this server");
    uint8_t feature[316] = {};
    MSHFEncodeHeader(feature, MSHFMessageTypeFeature, 284, gMSH2Session, 123, 1);
    MSHFWriteU64(feature + 32, 1);
    MSHFWriteU32(feature + 40, MSHFFeatureMaskSpectrum);
    MSHFWriteU32(feature + 44, MSHFFeatureStatusSystemMix);
    MSHFWriteF32(feature + 48, 48000);
    MSHFWriteF32(feature + 52, 0.2);
    MSHFWriteF32(feature + 56, 0.5);
    MSHFWriteF32(feature + 60, 0.75);
    sendto(server, feature, sizeof(feature), 0, (struct sockaddr *)&client, clientLength);
    PumpRunLoop();
    CHECK(MNMSH2HasFreshFrame() && fabs(gMSH2Spectrum[0] - 0.75) < 0.001,
          "real UDP feature reaches spectrum through CFSocket callback");
    auto deliver = [&]() {
        sendto(server, feature, sizeof(feature), 0, (struct sockaddr *)&client, clientLength);
        PumpRunLoop();
    };
    auto readRequest = [&]() {
        length = recvfrom(server, request, sizeof(request), 0,
                          (struct sockaddr *)&client, &clientLength);
        return length > 0 && MSHFDecodeHeader(request, length, &header);
    };
    gMSH2LastSubscribeTime = MNMSH2Now() - 6;
    MNMSH2SetWanted(YES);
    CHECK(readRequest() && header.sequence == 2 && header.serverInstanceID == 0 &&
          MSHFRequestPolicy::Classify(header, 123) == MSHFRequestPolicy::Action::Subscribe,
          "lease renews with an increasing sequence and restart-compatible instance");

    MSHFWriteF32(feature + 60, 0.1);
    deliver();
    CHECK(fabs(gMSH2Spectrum[0] - 0.75) < 0.001, "duplicate sequence cannot rewind the picture");
    MSHFWriteU64(feature + 24, 2);
    MSHFWriteU64(feature + 8, gMSH2Session + 1);
    deliver();
    CHECK(gMSH2FrameSequence == 1, "another session cannot update spectrum");
    MSHFWriteU64(feature + 8, gMSH2Session);
    int foreign = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    sendto(foreign, feature, sizeof(feature), 0, (struct sockaddr *)&client, clientLength);
    PumpRunLoop();
    close(foreign);
    CHECK(gMSH2FrameSequence == 1, "packets from another UDP port are ignored");

    MSHFWriteF32(feature + 60, NAN);
    MSHFWriteF32(feature + 64, 2);
    MSHFWriteF32(feature + 68, -1);
    deliver();
    CHECK(gMSH2Spectrum[0] == 0 && gMSH2Spectrum[1] == 1 && gMSH2Spectrum[2] == 0,
          "non-finite and out-of-range values cannot poison the animation");
    MSHFWriteU64(feature + 24, 3);
    MSHFWriteU32(feature + 44, MSHFFeatureStatusSilence | MSHFFeatureStatusSystemMix);
    deliver();
    CHECK(gMSH2RMS == 0 && gMSH2Spectrum[1] == 0 && MNMSH2HasFreshFrame(),
          "silence heartbeat stays connected and produces zero audio targets");
    gMSH2LastFrameTime = MNMSH2Now() - 2;
    CHECK(!MNMSH2HasFreshFrame(), "stale feature data expires");

    MSHFWriteU64(feature + 16, 456);
    MSHFWriteU64(feature + 24, 1);
    MSHFWriteU32(feature + 44, MSHFFeatureStatusSystemMix);
    MSHFWriteF32(feature + 60, 0.3);
    deliver();
    CHECK(MNMSH2HasFreshFrame() && gMSH2ServerInstance == 456 && gMSH2FrameSequence == 1,
          "server restart accepts a fresh instance with a reset frame sequence");
    MSHFWriteU64(feature + 24, 2);
    MSHFWriteU64(feature + 32, 2);
    deliver();
    MSHFWriteU64(feature + 24, 3);
    MSHFWriteU64(feature + 32, 1);
    MSHFWriteF32(feature + 60, 0.9);
    deliver();
    CHECK(gMSH2StreamEpoch == 2 && fabs(gMSH2Spectrum[0] - 0.3) < 0.001,
          "delayed packet from the previous stream cannot replace current audio");

    uint64_t oldSession = gMSH2Session;
    MNMSH2Stop();
    CHECK(readRequest() && header.sequence == 3 && header.serverInstanceID == 456 &&
          MSHFRequestPolicy::Classify(header, 456) == MSHFRequestPolicy::Action::Unsubscribe,
          "unsubscribe identifies the server and advances the request sequence");
    CHECK(!MNMSH2HasFreshFrame() && gMSH2Spectrum[0] == 0 && gMSH2RMS == 0,
          "pause and hide clear the previous audio frame");
    MNMSH2Start();
    CHECK(readRequest() && header.sequence == 1 && gMSH2Session != oldSession &&
          !MNMSH2HasFreshFrame(), "reconnect creates a new session without replaying old audio");
    deliver();
    CHECK(!MNMSH2HasFreshFrame(), "previous session packet remains invalid after reconnect");
    MSHFWriteU64(feature + 8, gMSH2Session);
    deliver();
    CHECK(MNMSH2HasFreshFrame(), "new session receives audio after reconnect");
    MNMSH2Stop();
    close(server);

    MNAudioPulseState steady = {};
    for (int i = 0; i < 300; ++i) MNAudioUpdatePulse(&steady, 0.8, 0.5, true, 1.0 / 60);
    CHECK(steady.pulse < 0.01, "steady loud audio does not manufacture repeated beats");
    auto countAccents = [](int framesPerBeat) {
        MNAudioPulseState state = {};
        int accents = 0;
        bool high = false;
        for (int i = 0; i < 480; ++i) {
            bool hit = i % framesPerBeat < 3;
            MNAudioUpdatePulse(&state, hit ? 0.9 : 0.05, hit ? 0.5 : 0.02, true, 1.0 / 60);
            bool nextHigh = state.pulse > 0.6;
            if (nextHigh && !high) ++accents;
            high = nextHigh;
        }
        return accents;
    };
    CHECK(countAccents(60) == 8 && countAccents(30) == 16,
          "different input accent rates produce different visual pulse rates");
    for (int i = 0; i < 120; ++i) MNAudioUpdatePulse(&steady, 1, 1, false, 1.0 / 60);
    CHECK(steady.pulse < 0.001, "missing audio fades to rest without periodic fallback");

    MNAppSetListening(YES);
    CHECK(gMNAppSocket != NULL, "player PCM receiver binds its dedicated loopback port");
    int player = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    setsockopt(player, SOL_SOCKET, SO_RCVTIMEO, &timeout, sizeof(timeout));
    sockaddr_in target = {};
    target.sin_len = sizeof(target);
    target.sin_family = AF_INET;
    target.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    target.sin_port = htons(MN_APP_PORT);
    MNAppFrame appFrame = {};
    appFrame.instance = 777;
    appFrame.sequence = 1;
    appFrame.pcmSequence = 10;
    appFrame.callbacks = 123;
    appFrame.pcmFrames = 48000;
    appFrame.hookMask = 7;
    appFrame.pid = 100;
    appFrame.status = MN_APP_STATUS_ACTIVE | MN_APP_STATUS_HOOKS_READY;
    appFrame.sampleRate = 48000;
    appFrame.rms = 0.2;
    appFrame.peak = 0.6;
    appFrame.method = 1;
    snprintf(appFrame.process, sizeof(appFrame.process), "CloudMusic");
    appFrame.spectrum[4] = 0.85;
    uint8_t appPacket[MN_APP_PACKET];
    auto deliverApp = [&] {
        MNAppEncode(appPacket, &appFrame);
        sendto(player, appPacket, sizeof(appPacket), 0, (sockaddr *)&target, sizeof(target));
        PumpRunLoop();
    };
    deliverApp();
    CHECK(MNAppHasFreshAudio() && fabs(gMNAppFrame.spectrum[4] - 0.85) < 0.001 &&
          !strcmp(gMNAppFrame.process, "CloudMusic"), "player UDP features reach the actual UI audio receiver");
    uint8_t ack[MN_APP_ACK_SIZE];
    ssize_t ackSize = recv(player, ack, sizeof(ack), 0);
    CHECK(ackSize == MN_APP_ACK_SIZE && !memcmp(ack, "MNAK", 4) &&
          MSHFReadU64(ack + 4) == 777, "UI returns a listener lease acknowledgement to the player");
    CHECK(gMNAppStatusFrame.callbacks == 123 && gMNAppStatusFrame.pcmFrames == 48000 &&
          gMNAppStatusFrame.hookMask == 7, "extended PCM diagnostics survive real wire decoding");
    double previousAudioTime = gMNAppLastAudio;
    appFrame.sequence = 2;
    appFrame.spectrum[4] = 0.3;
    deliverApp();
    CHECK(gMNAppLastAudio == previousAudioTime && fabs(gMNAppFrame.spectrum[4] - 0.85) < 0.001,
          "new packet with unchanged PCM generation cannot fake a fresh audio frame");
    appFrame.sequence = 3;
    appFrame.pcmSequence = 11;
    appFrame.spectrum[4] = 0.6;
    deliverApp();
    CHECK(gMNAppFrame.pcmSequence == 11 && gMNAppDelta > 0,
          "new PCM generation advances audio and measures spectral change");
    appFrame.sequence = 1; // Delayed old packet must still be rejected.
    appFrame.spectrum[4] = 0.1;
    deliverApp();
    CHECK(fabs(gMNAppFrame.spectrum[4] - 0.6) < 0.001,
          "duplicate player packet cannot replace newer spectrum");
    appFrame.instance = 888;
    appFrame.sequence = 4;
    appFrame.status = MN_APP_STATUS_HOOKS_READY;
    deliverApp();
    CHECK(MNAppHasFreshAudio() && gMNAppFrame.instance == 777,
          "another idle player cannot erase currently playing music");
    appFrame.instance = 777;
    appFrame.status = MN_APP_STATUS_ACTIVE | MN_APP_STATUS_HOOKS_READY;
    appFrame.rms = NAN;
    deliverApp();
    CHECK(gMNAppFrame.sequence == 3, "invalid player levels are rejected atomically");
    appFrame.rms = 0.2;
    appFrame.status = MN_APP_STATUS_HOOKS_READY;
    deliverApp();
    CHECK(!MNAppHasFreshAudio() && MNAppHasRecentStatus(),
          "player silence clears live audio while retaining hook diagnostics");
    appFrame.sequence = 5;
    appFrame.status = 0;
    deliverApp();
    CHECK(MNAppHasRecentStatus() && gMNAppStatus == 0,
          "missing hook engine is distinguishable from missing app injection");
    appFrame.sequence = 6;
    appFrame.pcmSequence = 12;
    appFrame.status = MN_APP_STATUS_ACTIVE | MN_APP_STATUS_HOOKS_READY;
    deliverApp();
    gMNAppLastAudio = MNMSH2Now() - 1;
    CHECK(!MNAppHasFreshAudio(), "stalled player stream cannot leave the previous spectrum live");
    MNAppSetListening(NO);
    CHECK(!gMNAppSocket && !MNAppHasFreshAudio() && !MNAppHasRecentStatus(),
          "disabling visualizer releases player listener and clears its data");
    close(player);
    return failures ? 1 : 0;
} }
