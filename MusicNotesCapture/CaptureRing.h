#ifndef MN_CAPTURE_RING_H
#define MN_CAPTURE_RING_H

#include <atomic>
#include <cstdint>
#include "PCM.h"

namespace MNCapture {

constexpr uint32_t kBlockFrames = 2048;
constexpr uint32_t kBlockCount = 32;
struct Block {
    float samples[kBlockFrames];
    uint64_t source;
    double sampleRate;
    uint64_t ticks;
    uint32_t count;
    uint32_t method;
};

struct Ring {
    Block blocks[kBlockCount]{};
    std::atomic<uint64_t> write{0};
    std::atomic<uint64_t> read{0};
    std::atomic<uint64_t> dropped{0};
    std::atomic_flag producer = ATOMIC_FLAG_INIT;
    uint64_t selectedSource = 0;
    uint64_t selectedAt = 0;
    uint32_t selectedPriority = 0;

    // Multiple audio entry points may run concurrently. Losers drop a quantum;
    // no realtime thread waits, allocates, logs, queries properties or sends UDP.
    void Push(const AudioBufferList *buffers, uint32_t frames,
              const AudioStreamBasicDescription &format, uint64_t source,
              uint32_t method, uint32_t priority, uint64_t ticks, uint64_t timeoutTicks) {
        frames = std::min({frames, AvailableFrames(buffers, format), uint32_t(8192)});
        if (!frames || producer.test_and_set(std::memory_order_acquire)) return;
        // A producer may have been descheduled after reading the clock.
        ticks = std::max(ticks, selectedAt);
        bool audible = false;
        for (uint32_t i = 0; i < std::min(frames, 64u); ++i)
            audible |= std::fabs(MonoSample(buffers, i, format)) > 0.00002f;
        if (!audible && selectedSource != source) {
            producer.clear(std::memory_order_release);
            return;
        }
        if (selectedSource != source && ticks - selectedAt < timeoutTicks &&
            priority <= selectedPriority) {
            producer.clear(std::memory_order_release);
            return;
        }
        selectedSource = source;
        selectedPriority = priority;
        if (audible) selectedAt = ticks;
        for (uint32_t offset = 0; offset < frames; offset += kBlockFrames) {
            uint64_t next = write.load(std::memory_order_relaxed);
            if (next - read.load(std::memory_order_acquire) >= kBlockCount) {
                dropped.fetch_add(1, std::memory_order_relaxed);
                break;
            }
            Block &block = blocks[next % kBlockCount];
            block.count = std::min(kBlockFrames, frames - offset);
            block.source = source;
            block.sampleRate = format.mSampleRate;
            block.method = method;
            block.ticks = ticks;
            for (uint32_t i = 0; i < block.count; ++i)
                block.samples[i] = MonoSample(buffers, offset + i, format);
            write.store(next + 1, std::memory_order_release);
        }
        producer.clear(std::memory_order_release);
    }
};

static_assert(std::atomic<uint64_t>::is_always_lock_free);
} // namespace MNCapture
#endif
