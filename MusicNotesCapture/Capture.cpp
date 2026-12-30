// MusicNotes 2.3: capture already-decoded player PCM. Only reduced features
// cross loopback. Audio callbacks only read immutable format snapshots and
// copy into a bounded lock-free ring; FFT, sockets and logs run on our queue.
#include "CaptureRing.h"
#include "../Shared/MNLiveSpectrum.h"
#include "../Shared/MNHookResolver.h"
#include "../Shared/MNAppProtocol.h"
#include "../AudioSnapshotServer2/FeatureDSP.h"
#include <CoreFoundation/CoreFoundation.h>
#include <dispatch/dispatch.h>
#include <mach/mach_time.h>
#include <arpa/inet.h>
#include <fcntl.h>
#include <sys/socket.h>
#include <unistd.h>
#include <cstdio>
#include <cstdlib>
#include <mutex>

namespace {
using namespace MNCapture;
constexpr size_t kSlots = 1024;
Ring gRing;
std::atomic<bool> gCaptureEnabled{false};
std::atomic<uint64_t> gCallbacks{0}, gPCMFrames{0};
std::atomic<uint32_t> gFormatMisses{0};
uint32_t gHookMask = 0;
mach_timebase_info_data_t gTimebase{};
uint64_t gSourceTimeout = 0;
std::mutex gConfigMutex;
AudioStreamBasicDescription gFormats[2048]{};
size_t gFormatCount = 0;

struct UnitState {
    AudioUnit unit = nullptr;
    std::atomic<bool> active{false};
    std::atomic<const AudioStreamBasicDescription *> format{nullptr};
    bool notifyAdded = false; // configuration thread only
    uint32_t priority = 1;
};
struct RenderContext {
    AURenderCallbackStruct original{};
    AudioUnit unit = nullptr;
    AudioUnitElement bus = 0;
    uint32_t priority = 1;
    std::atomic<const AudioStreamBasicDescription *> format{nullptr};
};
struct QueueState {
    AudioQueueRef queue = nullptr;
    AudioStreamBasicDescription format{};
    std::atomic<bool> active{false};
};
UnitState gUnits[kSlots];
RenderContext gContexts[kSlots];
QueueState gQueues[kSlots];
std::atomic<size_t> gUnitCount{0}, gContextCount{0}, gQueueCount{0};
thread_local unsigned gInsideRender = 0;

double Seconds(uint64_t ticks) {
    return static_cast<double>(ticks) * gTimebase.numer / gTimebase.denom / 1.0e9;
}
const AudioStreamBasicDescription *SaveFormat(const AudioStreamBasicDescription &format) {
    if (!SupportedFormat(format)) return nullptr;
    for (size_t i = 0; i < gFormatCount; ++i)
        if (!memcmp(&gFormats[i], &format, sizeof(format))) return &gFormats[i];
    if (gFormatCount == std::size(gFormats)) return nullptr;
    gFormats[gFormatCount] = format;
    return &gFormats[gFormatCount++];
}

UnitState *FindUnit(AudioUnit unit) {
    for (size_t i = gUnitCount.load(std::memory_order_acquire); i > 0; --i)
        if (gUnits[i - 1].active.load(std::memory_order_acquire) && gUnits[i - 1].unit == unit)
            return &gUnits[i - 1];
    return nullptr;
}

uint32_t UnitPriority(AudioUnit unit) {
    AudioComponentDescription description{};
    AudioComponent component = AudioComponentInstanceGetComponent(unit);
    if (component && AudioComponentGetDescription(component, &description) == noErr &&
        description.componentType == kAudioUnitType_Output) return 5;
    return 1;
}

void CopyPCM(const AudioBufferList *buffers, UInt32 frames,
              const AudioStreamBasicDescription *format, const void *source,
              uint32_t method, uint32_t priority) {
    if (!gCaptureEnabled.load(std::memory_order_relaxed)) return;
    gCallbacks.fetch_add(1, std::memory_order_relaxed);
    if (!format) { gFormatMisses.fetch_add(1, std::memory_order_relaxed); return; }
    gPCMFrames.fetch_add(std::min(frames, AvailableFrames(buffers, *format)), std::memory_order_relaxed);
    gRing.Push(buffers, frames, *format, reinterpret_cast<uintptr_t>(source),
               method, priority, mach_absolute_time(), gSourceTimeout);
}

OSStatus Notify(void *refcon, AudioUnitRenderActionFlags *flags,
                const AudioTimeStamp *, UInt32 bus, UInt32 frames, AudioBufferList *buffers) {
    auto *state = static_cast<UnitState *>(refcon);
    if (bus == 0 && flags && (*flags & kAudioUnitRenderAction_PostRender) &&
        !(*flags & kAudioUnitRenderAction_PostRenderError) &&
        state->active.load(std::memory_order_acquire) && !gInsideRender)
        CopyPCM(buffers, frames, state->format.load(std::memory_order_acquire), state, 3, 3);
    return noErr;
}

void RefreshUnit(AudioUnit unit) {
    std::lock_guard<std::mutex> lock(gConfigMutex);
    auto *state = FindUnit(unit);
    if (!state) {
        size_t count = gUnitCount.load(std::memory_order_relaxed);
        if (count >= kSlots) return;
        state = &gUnits[count];
        state->unit = unit;
        state->priority = UnitPriority(unit);
        state->active.store(true, std::memory_order_release);
        gUnitCount.store(count + 1, std::memory_order_release);
    }
    AudioStreamBasicDescription format{};
    UInt32 size = sizeof(format);
    bool valid = AudioUnitGetProperty(unit, kAudioUnitProperty_StreamFormat,
                    kAudioUnitScope_Output, 0, &format, &size) == noErr && size == sizeof(format);
    state->format.store(valid ? SaveFormat(format) : nullptr, std::memory_order_release);
    if (!state->notifyAdded) state->notifyAdded = AudioUnitAddRenderNotify(unit, Notify, state) == noErr;
    for (size_t i = 0; i < gContextCount.load(std::memory_order_acquire); ++i) {
        auto &context = gContexts[i];
        if (context.unit != unit) continue;
        size = sizeof(format);
        valid = AudioUnitGetProperty(unit, kAudioUnitProperty_StreamFormat,
                    kAudioUnitScope_Input, context.bus, &format, &size) == noErr && size == sizeof(format);
        context.format.store(valid ? SaveFormat(format) : nullptr, std::memory_order_release);
    }
}

OSStatus RenderThunk(void *refcon, AudioUnitRenderActionFlags *flags,
                     const AudioTimeStamp *time, UInt32 bus, UInt32 frames, AudioBufferList *buffers) {
    auto *context = static_cast<RenderContext *>(refcon);
    ++gInsideRender;
    OSStatus result = context->original.inputProc(context->original.inputProcRefCon,
                                                  flags, time, bus, frames, buffers);
    --gInsideRender;
    if (result == noErr)
        CopyPCM(buffers, frames, context->format.load(std::memory_order_acquire),
                context, 1, context->priority);
    return result;
}

decltype(&AudioUnitSetProperty) OriginalSetProperty = nullptr;
decltype(&AudioUnitInitialize) OriginalInitialize = nullptr;
decltype(&AudioUnitUninitialize) OriginalUninitialize = nullptr;
decltype(&AudioComponentInstanceDispose) OriginalDispose = nullptr;
decltype(&AudioUnitRender) OriginalRender = nullptr;
decltype(&AudioQueueNewOutput) OriginalNewOutput = nullptr;
decltype(&AudioQueueNewOutputWithDispatchQueue) OriginalNewOutputDispatch = nullptr;
decltype(&AudioQueueEnqueueBuffer) OriginalEnqueue = nullptr;
decltype(&AudioQueueEnqueueBufferWithParameters) OriginalEnqueueParameters = nullptr;
decltype(&AudioQueueDispose) OriginalQueueDispose = nullptr;

OSStatus SetProperty(AudioUnit unit, AudioUnitPropertyID property, AudioUnitScope scope,
                      AudioUnitElement bus, const void *data, UInt32 size) {
    AURenderCallbackStruct replacement{};
    if (property == kAudioUnitProperty_SetRenderCallback && scope == kAudioUnitScope_Input && bus == 0 &&
        data && size == sizeof(AURenderCallbackStruct)) {
        AURenderCallbackStruct callback;
        memcpy(&callback, data, sizeof(callback));
        if (callback.inputProc && reinterpret_cast<void *>(callback.inputProc) !=
                                  reinterpret_cast<void *>(&RenderThunk)) {
            std::lock_guard<std::mutex> lock(gConfigMutex);
            size_t count = gContextCount.load(std::memory_order_relaxed);
            if (count < kSlots) {
                auto &context = gContexts[count];
                context.original = callback;
                context.unit = unit;
                context.bus = bus;
                context.priority = UnitPriority(unit);
                AudioStreamBasicDescription format{};
                UInt32 formatSize = sizeof(format);
                if (AudioUnitGetProperty(unit, kAudioUnitProperty_StreamFormat, kAudioUnitScope_Input,
                    bus, &format, &formatSize) == noErr && formatSize == sizeof(format))
                    context.format.store(SaveFormat(format), std::memory_order_release);
                gContextCount.store(count + 1, std::memory_order_release);
                replacement = {RenderThunk, &context};
                data = &replacement;
            }
        }
    }
    OSStatus result = OriginalSetProperty(unit, property, scope, bus, data, size);
    if (result == noErr && (property == kAudioUnitProperty_StreamFormat ||
                            property == kAudioUnitProperty_SetRenderCallback)) RefreshUnit(unit);
    return result;
}
OSStatus Initialize(AudioUnit unit) {
    OSStatus result = OriginalInitialize(unit);
    if (result == noErr) RefreshUnit(unit);
    return result;
}
OSStatus Uninitialize(AudioUnit unit) {
    OSStatus result = OriginalUninitialize(unit);
    if (result == noErr) {
        std::lock_guard<std::mutex> lock(gConfigMutex);
        if (auto *state = FindUnit(unit)) state->format.store(nullptr, std::memory_order_release);
        for (size_t i = 0; i < gContextCount.load(); ++i)
            if (gContexts[i].unit == unit) gContexts[i].format.store(nullptr, std::memory_order_release);
    }
    return result;
}
OSStatus Dispose(AudioComponentInstance instance) {
    {
        std::lock_guard<std::mutex> lock(gConfigMutex);
        if (auto *state = FindUnit(instance)) {
            if (state->notifyAdded) AudioUnitRemoveRenderNotify(instance, Notify, state);
            state->active.store(false, std::memory_order_release);
        }
        for (size_t i = 0; i < gContextCount.load(); ++i)
            if (gContexts[i].unit == instance) gContexts[i].format.store(nullptr, std::memory_order_release);
    }
    return OriginalDispose(instance);
}
OSStatus Render(AudioUnit unit, AudioUnitRenderActionFlags *flags, const AudioTimeStamp *time,
                 UInt32 bus, UInt32 frames, AudioBufferList *buffers) {
    ++gInsideRender;
    OSStatus result = OriginalRender(unit, flags, time, bus, frames, buffers);
    --gInsideRender;
    if (result == noErr && !gInsideRender && bus == 0)
        if (auto *state = FindUnit(unit))
            CopyPCM(buffers, frames, state->format.load(std::memory_order_acquire), state, 2, 2);
    return result;
}

void RegisterQueue(AudioQueueRef queue, const AudioStreamBasicDescription *format) {
    if (queue && format && SupportedFormat(*format)) {
        std::lock_guard<std::mutex> lock(gConfigMutex);
        size_t count = gQueueCount.load(std::memory_order_relaxed);
        for (size_t i = 0; i < count; ++i)
            if (gQueues[i].active.load(std::memory_order_acquire) && gQueues[i].queue == queue) return;
        if (count < kSlots) {
            auto &state = gQueues[count];
            state.queue = queue;
            state.format = *format;
            state.active.store(true, std::memory_order_release);
            gQueueCount.store(count + 1, std::memory_order_release);
        }
    }
}
OSStatus NewOutput(const AudioStreamBasicDescription *format, AudioQueueOutputCallback callback,
                    void *user, CFRunLoopRef loop, CFStringRef mode, UInt32 flags, AudioQueueRef *queue) {
    OSStatus result = OriginalNewOutput(format, callback, user, loop, mode, flags, queue);
    if (result == noErr && queue) RegisterQueue(*queue, format);
    return result;
}
OSStatus NewOutputDispatch(AudioQueueRef *queue, const AudioStreamBasicDescription *format, UInt32 flags,
                            dispatch_queue_t callbackQueue, AudioQueueOutputCallbackBlock callback) {
    OSStatus result = OriginalNewOutputDispatch(queue, format, flags, callbackQueue, callback);
    if (result == noErr && queue) RegisterQueue(*queue, format);
    return result;
}
void CaptureQueue(AudioQueueRef queue, AudioQueueBufferRef buffer) {
    if (!buffer || !buffer->mAudioData) return;
    for (size_t i = gQueueCount.load(std::memory_order_acquire); i > 0; --i) {
        auto &state = gQueues[i - 1];
        if (!state.active.load(std::memory_order_acquire) || state.queue != queue) continue;
        AudioBufferList buffers = {1, {{state.format.mChannelsPerFrame,
                                       buffer->mAudioDataByteSize, buffer->mAudioData}}};
        CopyPCM(&buffers, buffer->mAudioDataByteSize / state.format.mBytesPerFrame,
                 &state.format, &state, 4, 4);
        return;
    }
}
OSStatus Enqueue(AudioQueueRef queue, AudioQueueBufferRef buffer, UInt32 packets,
                  const AudioStreamPacketDescription *descriptions) {
    // Copy while the caller owns the buffer; original enqueue may hand it to
    // another thread. Compressed queues are excluded by SupportedFormat.
    CaptureQueue(queue, buffer);
    return OriginalEnqueue(queue, buffer, packets, descriptions);
}
OSStatus EnqueueParameters(AudioQueueRef queue, AudioQueueBufferRef buffer, UInt32 packets,
    const AudioStreamPacketDescription *descriptions, UInt32 trimStart, UInt32 trimEnd,
    UInt32 parameterCount, const AudioQueueParameterEvent *parameters,
    const AudioTimeStamp *start, AudioTimeStamp *actual) {
    CaptureQueue(queue, buffer);
    return OriginalEnqueueParameters(queue, buffer, packets, descriptions, trimStart, trimEnd,
                                     parameterCount, parameters, start, actual);
}
OSStatus QueueDispose(AudioQueueRef queue, Boolean immediate) {
    OSStatus result = OriginalQueueDispose(queue, immediate);
    if (result == noErr)
        for (size_t i = 0; i < gQueueCount.load(std::memory_order_acquire); ++i)
            if (gQueues[i].queue == queue) gQueues[i].active.store(false, std::memory_order_release);
    return result;
}

// Compressed AudioQueue / custom decoder paths can bypass app AudioUnit
// callbacks. Observe the decoded output of existing AudioConverters as well.
struct ConverterState {
    AudioConverterRef converter = nullptr;
    AudioStreamBasicDescription format{};
    std::atomic<bool> active{false};
};
ConverterState gConverters[kSlots];
std::atomic<size_t> gConverterCount{0};
thread_local unsigned gInsideConversion = 0;
decltype(&AudioConverterNew) OriginalConverterNew = nullptr;
decltype(&AudioConverterNewSpecific) OriginalConverterNewSpecific = nullptr;
decltype(&AudioConverterDispose) OriginalConverterDispose = nullptr;
decltype(&AudioConverterFillComplexBuffer) OriginalConverterFill = nullptr;
decltype(&AudioConverterConvertComplexBuffer) OriginalConverterComplex = nullptr;
decltype(&AudioConverterConvertBuffer) OriginalConverterBuffer = nullptr;
void RegisterConverter(AudioConverterRef converter, const AudioStreamBasicDescription *output) {
    if (!converter || !output || !SupportedFormat(*output)) return;
    std::lock_guard<std::mutex> lock(gConfigMutex);
    size_t count = gConverterCount.load(std::memory_order_relaxed);
    for (size_t i = 0; i < count; ++i)
        if (gConverters[i].active.load(std::memory_order_acquire) &&
            gConverters[i].converter == converter) return;
    if (count >= kSlots) return;
    gConverters[count].converter = converter;
    gConverters[count].format = *output;
    gConverters[count].active.store(true, std::memory_order_release);
    gConverterCount.store(count + 1, std::memory_order_release);
}
OSStatus ConverterNew(const AudioStreamBasicDescription *input, const AudioStreamBasicDescription *output,
                      AudioConverterRef *converter) {
    OSStatus result = OriginalConverterNew(input, output, converter);
    if (result == noErr && converter) RegisterConverter(*converter, output);
    return result;
}
OSStatus ConverterNewSpecific(const AudioStreamBasicDescription *input, const AudioStreamBasicDescription *output,
                               UInt32 count, const AudioClassDescription *classes, AudioConverterRef *converter) {
    OSStatus result = OriginalConverterNewSpecific(input, output, count, classes, converter);
    if (result == noErr && converter) RegisterConverter(*converter, output);
    return result;
}
ConverterState *FindConverter(AudioConverterRef converter) {
    for (size_t i = gConverterCount.load(std::memory_order_acquire); i > 0; --i)
        if (gConverters[i - 1].active.load(std::memory_order_acquire) &&
            gConverters[i - 1].converter == converter) return &gConverters[i - 1];
    return nullptr;
}
void CaptureConverted(AudioConverterRef converter, const AudioBufferList *buffers, UInt32 frames) {
    if (auto *state = FindConverter(converter))
        CopyPCM(buffers, frames, &state->format, state, 5, 1);
}
OSStatus ConverterFill(AudioConverterRef converter, AudioConverterComplexInputDataProc callback, void *user,
                       UInt32 *packets, AudioBufferList *buffers, AudioStreamPacketDescription *descriptions) {
    ++gInsideConversion;
    OSStatus result = OriginalConverterFill(converter, callback, user, packets, buffers, descriptions);
    --gInsideConversion;
    if (result == noErr && !gInsideConversion && packets) CaptureConverted(converter, buffers, *packets);
    return result;
}
OSStatus ConverterComplex(AudioConverterRef converter, UInt32 frames, const AudioBufferList *input,
                          AudioBufferList *output) {
    ++gInsideConversion;
    OSStatus result = OriginalConverterComplex(converter, frames, input, output);
    --gInsideConversion;
    if (result == noErr && !gInsideConversion) CaptureConverted(converter, output, UINT32_MAX);
    return result;
}
OSStatus ConverterBuffer(AudioConverterRef converter, UInt32 inputSize, const void *input,
                          UInt32 *outputSize, void *output) {
    ++gInsideConversion;
    OSStatus result = OriginalConverterBuffer(converter, inputSize, input, outputSize, output);
    --gInsideConversion;
    if (result == noErr && !gInsideConversion && outputSize && output)
        if (auto *state = FindConverter(converter)) {
            if (!(state->format.mFormatFlags & kAudioFormatFlagIsNonInterleaved)) {
                AudioBufferList buffers = {1, {{state->format.mChannelsPerFrame, *outputSize, output}}};
                CaptureConverted(converter, &buffers, *outputSize / state->format.mBytesPerFrame);
            }
        }
    return result;
}
OSStatus ConverterDispose(AudioConverterRef converter) {
    OSStatus result = OriginalConverterDispose(converter);
    if (result == noErr)
        if (auto *state = FindConverter(converter)) state->active.store(false, std::memory_order_release);
    return result;
}

struct Analyzer {
    float rolling[2048]{}, input[2048]{}, real[1024]{}, imag[1024]{}, power[1025]{}, window[2048]{};
    float spectrum[64]{};
    uint32_t write = 0, count = 0, method = 0;
    uint64_t source = 0, lastTicks = 0;
    double sampleRate = 0;
    FFTSetup setup = nullptr;
    float windowGain = 1;
} gAnalyzer;
int gSocket = -1;
MNAppFrame gFrame{};
uint64_t gLastAck = 0, gLastSend = 0, gLastAnalyzedWrite = 0;
bool gHooksReady = false;
dispatch_source_t gTimer = nullptr;
bool gFastTimer = true;

void Analyze() {
    const uint64_t now = mach_absolute_time();
    uint8_t ack[MN_APP_ACK_SIZE + 1];
    sockaddr_in sender{};
    socklen_t senderSize = sizeof(sender);
    // Bounded read work, on the analysis queue only.
    for (unsigned i = 0; i < 16; ++i) {
        ssize_t size = recvfrom(gSocket, ack, sizeof(ack), 0,
                                reinterpret_cast<sockaddr *>(&sender), &senderSize);
        if (size < 0) break;
        if (size == MN_APP_ACK_SIZE && sender.sin_addr.s_addr == htonl(INADDR_LOOPBACK) &&
            sender.sin_port == htons(MN_APP_PORT) && !memcmp(ack, "MNAK", 4) &&
            MSHFReadU64(ack + 4) == gFrame.instance &&
            MSHFReadU64(ack + 12) <= gFrame.sequence) gLastAck = now;
    }
    uint64_t read = gRing.read.load(std::memory_order_relaxed);
    const uint64_t write = gRing.write.load(std::memory_order_acquire);
    while (read != write) {
        const Block &block = gRing.blocks[read % kBlockCount];
        if (gAnalyzer.source != block.source || gAnalyzer.sampleRate != block.sampleRate) {
            gAnalyzer.source = block.source;
            gAnalyzer.sampleRate = block.sampleRate;
            gAnalyzer.count = gAnalyzer.write = 0;
            memset(gAnalyzer.spectrum, 0, sizeof(gAnalyzer.spectrum));
        }
        for (uint32_t i = 0; i < block.count; ++i) {
            gAnalyzer.rolling[gAnalyzer.write] = block.samples[i];
            gAnalyzer.write = (gAnalyzer.write + 1) % 2048;
            gAnalyzer.count = std::min(gAnalyzer.count + 1, 2048u);
        }
        gAnalyzer.lastTicks = block.ticks;
        gAnalyzer.method = block.method;
        gRing.read.store(++read, std::memory_order_release);
    }
    bool listener = gLastAck && Seconds(now - gLastAck) < 3;
    gCaptureEnabled.store(listener, std::memory_order_relaxed);
    if (gTimer && listener != gFastTimer) {
        gFastTimer = listener;
        dispatch_source_set_timer(gTimer, dispatch_time(DISPATCH_TIME_NOW, 0),
                                   NSEC_PER_SEC / (listener ? 60 : 5), NSEC_PER_MSEC);
    }
    bool recent = gAnalyzer.lastTicks && Seconds(now - gAnalyzer.lastTicks) < 0.35;
    // Never re-FFT an unchanged window on the timer. A packet counter alone
    // is not evidence that the player delivered any new PCM.
    bool ready = listener && recent && gAnalyzer.count == 2048 && write != gLastAnalyzedWrite;
    if (!ready && gLastSend && Seconds(now - gLastSend) < 0.75) return;
    gFrame.status = gHooksReady ? MN_APP_STATUS_HOOKS_READY : 0;
    gFrame.callbacks = gCallbacks.load(std::memory_order_relaxed);
    gFrame.pcmFrames = gPCMFrames.load(std::memory_order_relaxed);
    gFrame.dropped = gRing.dropped.load(std::memory_order_relaxed);
    gFrame.pcmSequence = write;
    gFrame.units = (uint32_t)gUnitCount.load(std::memory_order_acquire);
    gFrame.contexts = (uint32_t)gContextCount.load(std::memory_order_acquire);
    gFrame.queues = (uint32_t)gQueueCount.load(std::memory_order_acquire);
    gFrame.converters = (uint32_t)gConverterCount.load(std::memory_order_acquire);
    gFrame.hookMask = gHookMask;
    gFrame.formatMisses = gFormatMisses.load(std::memory_order_relaxed);
    gFrame.sampleRate = static_cast<float>(gAnalyzer.sampleRate);
    gFrame.method = gAnalyzer.method;
    gFrame.rms = gFrame.peak = 0;
    memset(gFrame.spectrum, 0, sizeof(gFrame.spectrum));
    if (ready) {
        gLastAnalyzedWrite = write;
        for (unsigned i = 0; i < 2048; ++i)
            gAnalyzer.input[i] = gAnalyzer.rolling[(gAnalyzer.write + i) % 2048];
        vDSP_rmsqv(gAnalyzer.input, 1, &gFrame.rms, 2048);
        vDSP_maxmgv(gAnalyzer.input, 1, &gFrame.peak, 2048);
        if (gFrame.rms > 0.0001f) {
            gFrame.status |= MN_APP_STATUS_ACTIVE;
            float mean = 0;
            vDSP_meanv(gAnalyzer.input, 1, &mean, 2048);
            mean = -mean;
            vDSP_vsadd(gAnalyzer.input, 1, &mean, gAnalyzer.input, 1, 2048);
            vDSP_vmul(gAnalyzer.input, 1, gAnalyzer.window, 1, gAnalyzer.input, 1, 2048);
            MSHFFeatureDSP::ComputeNormalizedPower(gAnalyzer.input, 2048, 11,
                gAnalyzer.setup, gAnalyzer.windowGain, gAnalyzer.real, gAnalyzer.imag, gAnalyzer.power);
            float db[64];
            const float nyquist = std::min(gFrame.sampleRate * 0.5f, 16000.0f);
            const float ratio = powf(nyquist / 45.0f, 1.0f / 64.0f);
            float lower = 45;
            for (unsigned band = 0; band < 64; ++band) {
                float upper = lower * ratio;
                // Fractional bin overlap avoids empty low-frequency bands.
                float sum = 0, weightSum = 0, width = gFrame.sampleRate / 2048;
                int begin = std::max(1, static_cast<int>(floorf(lower / width - 0.5f)));
                int end = std::min(1024, static_cast<int>(ceilf(upper / width + 0.5f)));
                for (int bin = begin; bin <= end; ++bin) {
                    float overlap = std::max(0.0f, std::min(upper, (bin + 0.5f) * width) -
                                                       std::max(lower, (bin - 0.5f) * width));
                    sum += gAnalyzer.power[bin] * overlap;
                    weightSum += overlap;
                }
                db[band] = 10 * log10f(std::max(sum / std::max(weightSum, 0.00001f), 1.0e-8f));
                lower = upper;
            }
            float target[64];
            // Absolute dB mapping preserves loud/quiet changes. Frame-relative
            // max normalization made different loudness levels look identical.
            MNShapeLiveSpectrum(db, 64, target);
            auto smoothing = MSHFFeatureDSP::MakeSmoothingCoefficients(1.0 / 60);
            smoothing.release = 1.0f - expf(-1.0f / (60 * 0.095f));
            for (unsigned i = 0; i < 64; ++i) {
                gAnalyzer.spectrum[i] = MSHFFeatureDSP::Smooth(gAnalyzer.spectrum[i], target[i], smoothing);
                gFrame.spectrum[i] = gAnalyzer.spectrum[i];
            }
        }
    }
    ++gFrame.sequence;
    uint8_t packet[MN_APP_PACKET];
    MNAppEncode(packet, &gFrame);
    sockaddr_in destination{};
    destination.sin_len = sizeof(destination);
    destination.sin_family = AF_INET;
    destination.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    destination.sin_port = htons(MN_APP_PORT);
    sendto(gSocket, packet, sizeof(packet), 0,
            reinterpret_cast<sockaddr *>(&destination), sizeof(destination));
    gLastSend = now;
}

#ifndef MN_CAPTURE_HOST_TEST
__attribute__((constructor)) void Start() {
    if (mach_timebase_info(&gTimebase) != KERN_SUCCESS || !gTimebase.denom) return;
    gSourceTimeout = static_cast<uint64_t>(0.4 * 1.0e9 * gTimebase.denom / gTimebase.numer);
    gAnalyzer.setup = vDSP_create_fftsetup(11, kFFTRadix2);
    if (!gAnalyzer.setup) return;
    vDSP_hann_window(gAnalyzer.window, 2048, vDSP_HANN_DENORM);
    vDSP_measqv(gAnalyzer.window, 1, &gAnalyzer.windowGain, 2048);
    gSocket = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    if (gSocket < 0) return;
    fcntl(gSocket, F_SETFL, O_NONBLOCK);
    sockaddr_in local{};
    local.sin_len = sizeof(local);
    local.sin_family = AF_INET;
    local.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    if (bind(gSocket, reinterpret_cast<sockaddr *>(&local), sizeof(local))) { close(gSocket); return; }
    arc4random_buf(&gFrame.instance, sizeof(gFrame.instance));
    if (!gFrame.instance) gFrame.instance = 1;
    gFrame.pid = static_cast<uint32_t>(getpid());
    snprintf(gFrame.process, sizeof(gFrame.process), "%s", getprogname());
    std::string backend;
    MNHookFunction hook = MNResolveHookFunction(reinterpret_cast<void *>(&Start), &backend);
    if (hook) {
#define MN_HOOK(name, replacement) hook(reinterpret_cast<void *>(name), \
    reinterpret_cast<void *>(&replacement), reinterpret_cast<void **>(&Original##replacement))
        MN_HOOK(AudioUnitSetProperty, SetProperty);
        MN_HOOK(AudioUnitInitialize, Initialize);
        MN_HOOK(AudioUnitUninitialize, Uninitialize);
        MN_HOOK(AudioComponentInstanceDispose, Dispose);
        MN_HOOK(AudioUnitRender, Render);
        MN_HOOK(AudioQueueNewOutput, NewOutput);
        MN_HOOK(AudioQueueNewOutputWithDispatchQueue, NewOutputDispatch);
        MN_HOOK(AudioQueueEnqueueBuffer, Enqueue);
        MN_HOOK(AudioQueueEnqueueBufferWithParameters, EnqueueParameters);
        MN_HOOK(AudioQueueDispose, QueueDispose);
        MN_HOOK(AudioConverterNew, ConverterNew);
        MN_HOOK(AudioConverterNewSpecific, ConverterNewSpecific);
        MN_HOOK(AudioConverterDispose, ConverterDispose);
        MN_HOOK(AudioConverterFillComplexBuffer, ConverterFill);
        MN_HOOK(AudioConverterConvertComplexBuffer, ConverterComplex);
        MN_HOOK(AudioConverterConvertBuffer, ConverterBuffer);
#undef MN_HOOK
        if (OriginalSetProperty && OriginalInitialize && OriginalRender) gHookMask |= 1;
        if (OriginalNewOutput && OriginalEnqueue) gHookMask |= 2;
        if (OriginalConverterNew && OriginalConverterFill) gHookMask |= 4;
        gHooksReady = gHookMask != 0;
    }
    // Diagnostics remain available even if the installed injector supplies no
    // hook API. The SpringBoard pane can distinguish this from a missing dylib.
    fprintf(stderr, "[MusicNotesCapture 2.3.6] %s hooks=%d backend=%s\n",
             gFrame.process, gHooksReady, backend.c_str());
    dispatch_queue_t queue = dispatch_queue_create("com.ziggy.musicnotes.player-analysis", DISPATCH_QUEUE_SERIAL);
    gTimer = dispatch_source_create(DISPATCH_SOURCE_TYPE_TIMER, 0, 0, queue);
    if (gTimer) {
        dispatch_source_set_timer(gTimer, dispatch_time(DISPATCH_TIME_NOW, 0),
                                   NSEC_PER_SEC / 60, NSEC_PER_MSEC);
        dispatch_source_set_event_handler(gTimer, ^{ Analyze(); });
        dispatch_resume(gTimer);
    }
}
#endif
} // namespace
