#define MN_CAPTURE_HOST_TEST 1
#include "../Capture.cpp"
#include "../../Shared/MNRingGeometry.h"
#include <thread>
#include <vector>

static int failures = 0;
#define CHECK(value, label) do { if (!(value)) { fprintf(stderr, "FAIL: %s\n", label); ++failures; } \
                                else printf("PASS: %s\n", label); } while (0)

static AudioStreamBasicDescription FloatFormat(unsigned channels = 1, bool planar = false) {
    AudioStreamBasicDescription format{};
    format.mSampleRate = 48000;
    format.mFormatID = kAudioFormatLinearPCM;
    format.mFormatFlags = kAudioFormatFlagsNativeFloatPacked |
                         (planar ? kAudioFormatFlagIsNonInterleaved : 0);
    format.mFramesPerPacket = 1;
    format.mChannelsPerFrame = channels;
    format.mBitsPerChannel = 32;
    format.mBytesPerFrame = 4 * (planar ? 1 : channels);
    format.mBytesPerPacket = format.mBytesPerFrame;
    return format;
}

static OSStatus FillCallback(void *refcon, AudioUnitRenderActionFlags *flags, const AudioTimeStamp *,
                              UInt32, UInt32 frames, AudioBufferList *buffers) {
    ++*static_cast<unsigned *>(refcon);
    if (flags) *flags &= ~kAudioUnitRenderAction_OutputIsSilence;
    for (UInt32 channel = 0; channel < buffers->mNumberBuffers; ++channel) {
        float *samples = static_cast<float *>(buffers->mBuffers[channel].mData);
        for (UInt32 i = 0; i < frames; ++i) samples[i] = 0.25f;
    }
    return noErr;
}

int main() {
    mach_timebase_info(&gTimebase);
    gCaptureEnabled.store(true);
    gSourceTimeout = 100;
    auto format = FloatFormat();
    CHECK(SupportedFormat(format), "Float32 PCM accepted");
    auto pcm16 = format;
    pcm16.mFormatFlags = kAudioFormatFlagIsSignedInteger | kAudioFormatFlagIsPacked;
    pcm16.mBitsPerChannel = 16;
    pcm16.mBytesPerPacket = pcm16.mBytesPerFrame = 2;
    int16_t ints[] = {-32768, 0, 16384, 32767};
    CHECK(SupportedFormat(pcm16) && ReadSample(ints, 0, pcm16) == -1 &&
          ReadSample(ints, 2, pcm16) == 0.5f, "signed 16-bit player PCM converts correctly");
    auto bad = format;
    bad.mFormatID = kAudioFormatMPEG4AAC;
    CHECK(!SupportedFormat(bad), "compressed AudioQueue packets are never interpreted as PCM");
    bad = format; bad.mBytesPerFrame = 2;
    CHECK(!SupportedFormat(bad), "invalid frame stride is rejected");
    float stereo[] = {0.5f, -0.5f, 0.25f, -0.25f};
    AudioBufferList list = {1, {{2, sizeof(stereo), stereo}}};
    auto stereoFormat = FloatFormat(2);
    CHECK(AvailableFrames(&list, stereoFormat) == 2 && MonoSample(&list, 0, stereoFormat) == 0.5f,
          "opposite-phase stereo is not cancelled to silence");
    float nonfinite[] = {NAN, INFINITY, -2, 2};
    CHECK(ReadSample(nonfinite, 0, format) == 0 && ReadSample(nonfinite, 3, format) == 1,
          "nonfinite and clipped input is sanitized before publication");

    // Use a real in-process mixer (no output device) to exercise the exact
    // callback replacement and original forwarding used by the injected dylib.
    OriginalSetProperty = AudioUnitSetProperty;
    OriginalInitialize = AudioUnitInitialize;
    OriginalUninitialize = AudioUnitUninitialize;
    OriginalDispose = AudioComponentInstanceDispose;
    OriginalRender = AudioUnitRender;
    AudioComponentDescription componentDescription{};
    componentDescription.componentType = kAudioUnitType_Mixer;
    componentDescription.componentSubType = kAudioUnitSubType_MultiChannelMixer;
    componentDescription.componentManufacturer = kAudioUnitManufacturer_Apple;
    AudioComponent component = AudioComponentFindNext(nullptr, &componentDescription);
    AudioUnit mixer = nullptr;
    OSStatus created = component ? AudioComponentInstanceNew(component, &mixer) : -1;
    CHECK(created == noErr && mixer, "real AudioUnit mixer is available for hook forwarding test");
    if (mixer) {
        unsigned callbacks = 0;
        AURenderCallbackStruct callback{FillCallback, &callbacks};
        auto planarFormat = FloatFormat(1, true);
        OSStatus inputFormat = SetProperty(mixer, kAudioUnitProperty_StreamFormat, kAudioUnitScope_Input,
                                            0, &planarFormat, sizeof(planarFormat));
        OSStatus outputFormat = SetProperty(mixer, kAudioUnitProperty_StreamFormat, kAudioUnitScope_Output,
                                             0, &planarFormat, sizeof(planarFormat));
        OSStatus callbackSet = SetProperty(mixer, kAudioUnitProperty_SetRenderCallback, kAudioUnitScope_Input,
                                            0, &callback, sizeof(callback));
        AudioUnitSetParameter(mixer, kMultiChannelMixerParam_Enable, kAudioUnitScope_Input, 0, 1, 0);
        AudioUnitSetParameter(mixer, kMultiChannelMixerParam_Volume, kAudioUnitScope_Input, 0, 1, 0);
        AudioUnitSetParameter(mixer, kMultiChannelMixerParam_Volume, kAudioUnitScope_Output, 0, 1, 0);
        OSStatus initialized = Initialize(mixer);
        CHECK(inputFormat == noErr && outputFormat == noErr && callbackSet == noErr && initialized == noErr,
              "hooked lifecycle installs original callback and valid immutable format");
        float output[256]{};
        AudioBufferList rendered = {1, {{1, sizeof(output), output}}};
        AudioTimeStamp timestamp{};
        timestamp.mFlags = kAudioTimeStampSampleTimeValid;
        AudioUnitRenderActionFlags flags = 0;
        uint64_t before = gRing.write.load();
        OSStatus result = Render(mixer, &flags, &timestamp, 0, 256, &rendered);
        CHECK(result == noErr && callbacks == 1 && fabs(output[128] - 0.25f) < 0.001,
              "real mixer render preserves callback count, return status and PCM output");
        CHECK(gRing.write.load() > before,
              "real AudioUnit callback wrapper publishes player PCM to the analysis ring");
        CHECK(Uninitialize(mixer) == noErr && Dispose(mixer) == noErr,
              "hooked uninitialize and dispose preserve AudioUnit lifecycle behavior");
        gRing.read.store(gRing.write.load());
    }

    // Exercise the newly hooked decoder APIs with a real system converter.
    OriginalConverterNew = AudioConverterNew;
    OriginalConverterNewSpecific = AudioConverterNewSpecific;
    OriginalConverterDispose = AudioConverterDispose;
    OriginalConverterFill = AudioConverterFillComplexBuffer;
    OriginalConverterComplex = AudioConverterConvertComplexBuffer;
    OriginalConverterBuffer = AudioConverterConvertBuffer;
    AudioConverterRef converter = nullptr;
    CHECK(ConverterNew(&pcm16, &format, &converter) == noErr && FindConverter(converter),
          "real AudioConverter output format is registered outside the audio callback");
    if (converter) {
        int16_t input[256]; float converted[256]{};
        std::fill(std::begin(input), std::end(input), 8192);
        UInt32 outputSize = sizeof(converted);
        uint64_t before = gRing.write.load();
        OSStatus result = ConverterBuffer(converter, sizeof(input), input, &outputSize, converted);
        CHECK(result == noErr && outputSize == sizeof(converted) && fabs(converted[128] - 0.25f) < 0.001,
              "converter hook preserves real decoded output bytes and status");
        CHECK(gRing.write.load() > before,
              "decoded PCM from AudioConverter reaches the analysis ring");
        AudioBufferList in = {1, {{1, sizeof(input), input}}};
        AudioBufferList out = {1, {{1, sizeof(converted), converted}}};
        AudioConverterReset(converter);
        CHECK(ConverterComplex(converter, 256, &in, &out) == noErr && fabs(converted[0] - 0.25f) < 0.001,
              "complex-buffer converter forwarding preserves PCM");
        AudioConverterReset(converter);
        struct InputState { int16_t *samples; bool supplied; } inputState{input, false};
        auto supply = [](AudioConverterRef, UInt32 *packets, AudioBufferList *buffers,
                          AudioStreamPacketDescription **, void *user) -> OSStatus {
            auto *state = static_cast<InputState *>(user);
            *packets = state->supplied ? 0 : std::min(*packets, UInt32(256));
            buffers->mNumberBuffers = 1;
            buffers->mBuffers[0] = {1, *packets * 2, state->samples};
            state->supplied = true;
            return noErr;
        };
        UInt32 packets = 256;
        out.mBuffers[0].mDataByteSize = sizeof(converted);
        CHECK(ConverterFill(converter, supply, &inputState, &packets, &out, nullptr) == noErr &&
              packets == 256 && fabs(converted[128] - 0.25f) < 0.001,
              "fill-complex converter forwards input callback and captures decoded frames");
        CHECK(ConverterDispose(converter) == noErr && !FindConverter(converter),
              "disposed converter cannot remain an active PCM source");
        gRing.read.store(gRing.write.load());
    }

    static Ring ring;
    float samples[2048];
    std::fill(std::begin(samples), std::end(samples), 0.25f);
    list = {1, {{1, sizeof(samples), samples}}};
    ring.Push(&list, 2048, format, 1, 1, 1, 1000, 100);
    CHECK(ring.write.load() == 1 && ring.blocks[0].samples[2047] == 0.25f,
          "complete PCM quantum is copied before atomic publication");
    ring.Push(&list, 2048, format, 2, 2, 1, 1001, 100);
    CHECK(ring.write.load() == 1, "concurrent lower-priority source cannot interleave audio");
    ring.Push(&list, 2048, format, 2, 2, 5, 1002, 100);
    CHECK(ring.write.load() == 2 && ring.blocks[1].source == 2,
          "output-unit callback supersedes an intermediate mixer");
    ring.Push(&list, 2048, format, 1, 1, 1, 1200, 100);
    CHECK(ring.write.load() == 3, "source can change after the previous source becomes stale");
    for (unsigned i = 0; i < 50; ++i) ring.Push(&list, 2048, format, 1, 1, 1, 1201 + i, 100);
    CHECK(ring.write.load() == kBlockCount && ring.dropped.load() > 0,
          "full ring drops new quanta instead of overwriting unread PCM");
    static Ring silenceRing;
    silenceRing.Push(&list, 2048, format, 5, 1, 5, 1000, 100);
    std::fill(std::begin(samples), std::end(samples), 0);
    silenceRing.Push(&list, 2048, format, 5, 1, 5, 1150, 100);
    std::fill(std::begin(samples), std::end(samples), 0.25f);
    silenceRing.Push(&list, 2048, format, 2, 1, 1, 1200, 100);
    CHECK(silenceRing.selectedSource == 2,
          "silent output callbacks cannot permanently starve a live lower-priority PCM source");

    // Concurrent producer/consumer: check every consumed sample has the same
    // generation marker, so a partially overwritten block cannot pass.
    static Ring concurrent;
    std::atomic<bool> done{false};
    std::thread producer([&] {
        float local[64];
        AudioBufferList buffers = {1, {{1, sizeof(local), local}}};
        for (unsigned i = 1; i < 20000; ++i) {
            std::fill(std::begin(local), std::end(local), (i % 100) / 100.0f);
            concurrent.Push(&buffers, 64, format, 7, 1, 1, i, 0);
        }
        done.store(true, std::memory_order_release);
    });
    bool intact = true;
    unsigned consumed = 0;
    do {
        auto read = concurrent.read.load(std::memory_order_relaxed);
        auto write = concurrent.write.load(std::memory_order_acquire);
        while (read < write) {
            const Block &block = concurrent.blocks[read % kBlockCount];
            for (unsigned i = 1; i < block.count; ++i) intact &= block.samples[0] == block.samples[i];
            ++consumed;
            concurrent.read.store(++read, std::memory_order_release);
        }
    } while (!done.load(std::memory_order_acquire) || concurrent.read.load() < concurrent.write.load());
    producer.join();
    CHECK(intact && consumed > 0, "concurrent capture and analysis preserve complete block contents");

    // Exercise the production FFT, serialization and real UDP sender with
    // basic isolated test tones, without a music recording or audio output.
    int receiver = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    sockaddr_in address{};
    address.sin_len = sizeof(address); address.sin_family = AF_INET;
    address.sin_port = htons(MN_APP_PORT); address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    if (bind(receiver, reinterpret_cast<sockaddr *>(&address), sizeof(address))) { perror("bind"); return 2; }
    timeval timeout{1, 0};
    setsockopt(receiver, SOL_SOCKET, SO_RCVTIMEO, &timeout, sizeof(timeout));
    gSocket = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    fcntl(gSocket, F_SETFL, O_NONBLOCK);
    gFrame.instance = 123; gFrame.pid = static_cast<uint32_t>(getpid());
    snprintf(gFrame.process, sizeof(gFrame.process), "HostPCMTest");
    gHooksReady = true;
    gAnalyzer.setup = vDSP_create_fftsetup(11, kFFTRadix2);
    vDSP_hann_window(gAnalyzer.window, 2048, vDSP_HANN_DENORM);
    vDSP_measqv(gAnalyzer.window, 1, &gAnalyzer.windowGain, 2048);
    auto tonePacket = [&](float frequency, uint64_t source, float amplitude = 0.5f) {
        for (unsigned i = 0; i < 2048; ++i) samples[i] = amplitude * sinf(2 * M_PI * frequency * i / 48000);
        gLastAck = mach_absolute_time();
        gRing.Push(&list, 2048, format, source, 1, 1, mach_absolute_time(), 0);
        Analyze();
        uint8_t packet[MN_APP_PACKET + 1];
        ssize_t count = recvfrom(receiver, packet, sizeof(packet), 0, nullptr, nullptr);
        MNAppFrame frame{};
        CHECK(count == MN_APP_PACKET && MNAppDecode(packet, count, &frame) &&
              (frame.status & MN_APP_STATUS_ACTIVE), "real PCM produces a valid live spectrum datagram");
        return frame;
    };
    auto bass = tonePacket(93.75, 11);
    auto treble = tonePacket(3000, 12);
    int bassBand = static_cast<int>(std::max_element(std::begin(bass.spectrum), std::end(bass.spectrum)) - bass.spectrum);
    int trebleBand = static_cast<int>(std::max_element(std::begin(treble.spectrum), std::end(treble.spectrum)) - treble.spectrum);
    CHECK(bassBand < 18 && trebleBand > 35 && bassBand != trebleBand,
          "low and high PCM tones produce different frequency-band peaks");
    CHECK(fabs(bass.rms - 0.353553) < 0.002, "feature RMS matches captured PCM amplitude");
    auto quiet = tonePacket(93.75, 13, 0.05f);
    float bassMax = *std::max_element(std::begin(bass.spectrum), std::end(bass.spectrum));
    float quietMax = *std::max_element(std::begin(quiet.spectrum), std::end(quiet.spectrum));
    CHECK(quiet.rms < bass.rms * 0.11f && quietMax < bassMax * 0.65f,
          "same pitch at lower PCM amplitude produces a visibly lower spectrum");
    float delta = 0;
    for (unsigned i = 0; i < 64; ++i) delta += fabs(bass.spectrum[i] - treble.spectrum[i]);
    CHECK(delta > 1.0, "equal-loudness bass and treble produce different spectrum shapes");
    // No new PCM: the timer must not manufacture another active FFT packet.
    uint64_t previousSequence = gFrame.sequence;
    Analyze();
    CHECK(gFrame.sequence == previousSequence,
          "analysis timer never republishes an unchanged PCM window as fresh audio");
    CHECK(quiet.pcmFrames > 0 && quiet.callbacks > 0 && quiet.pcmSequence > 0,
          "wire diagnostics carry actual PCM and callback progress");
    gLastAck = 0; gLastSend = 0;
    Analyze();
    uint8_t packet[MN_APP_PACKET];
    auto count = recv(receiver, packet, sizeof(packet), 0);
    MNAppFrame frame{};
    CHECK(count == MN_APP_PACKET && MNAppDecode(packet, count, &frame) &&
          !(frame.status & MN_APP_STATUS_ACTIVE), "no listener lease means no active FFT stream");

    bool indices = true, bounds = true;
    for (unsigned i = 0; i <= 960; ++i) {
        double fraction = i / 960.0;
        indices &= MNRingBandIndex(fraction) >= 0 && MNRingBandIndex(fraction) < 64;
        bounds &= MNRingRadius(300, fraction, 1, 1, 1) < 150;
    }
    CHECK(indices && bounds, "neon ring indices and maximum spikes stay inside drawing bounds");
    CHECK(MNRingBandIndex(0) == MNRingBandIndex(0.5) && MNRingBandIndex(0.25) == 63,
          "real bass drives both vertical poles and high frequencies drive the sides");
    close(gSocket); close(receiver);
    vDSP_destroy_fftsetup(gAnalyzer.setup);
    return failures ? 1 : 0;
}
