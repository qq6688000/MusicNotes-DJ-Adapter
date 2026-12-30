#ifndef MN_CAPTURE_PCM_H
#define MN_CAPTURE_PCM_H

#include <AudioToolbox/AudioToolbox.h>
#include <algorithm>
#include <cmath>
#include <cstring>

namespace MNCapture {

inline bool SupportedFormat(const AudioStreamBasicDescription &f) {
    if (f.mFormatID != kAudioFormatLinearPCM || !std::isfinite(f.mSampleRate) ||
        f.mSampleRate < 8000 || f.mSampleRate > 384000 ||
        f.mChannelsPerFrame < 1 || f.mChannelsPerFrame > 8 ||
        (f.mFormatFlags & kAudioFormatFlagIsBigEndian)) return false;
    bool floating = (f.mFormatFlags & kAudioFormatFlagIsFloat) != 0;
    bool signedInt = (f.mFormatFlags & kAudioFormatFlagIsSignedInteger) != 0;
    if (!(f.mFormatFlags & kAudioFormatFlagIsPacked)) return false;
    if (floating ? f.mBitsPerChannel != 32 :
        (!signedInt || (f.mBitsPerChannel != 16 && f.mBitsPerChannel != 32))) return false;
    UInt32 channels = (f.mFormatFlags & kAudioFormatFlagIsNonInterleaved) ? 1 : f.mChannelsPerFrame;
    return f.mBytesPerFrame == channels * (f.mBitsPerChannel / 8);
}

inline UInt32 AvailableFrames(const AudioBufferList *buffers,
                              const AudioStreamBasicDescription &format) {
    if (!buffers || !SupportedFormat(format) || buffers->mNumberBuffers == 0 ||
        buffers->mNumberBuffers > 8) return 0;
    bool planar = (format.mFormatFlags & kAudioFormatFlagIsNonInterleaved) != 0;
    UInt32 count = planar ? format.mChannelsPerFrame : 1;
    if (buffers->mNumberBuffers < count) return 0;
    UInt32 frames = UINT32_MAX;
    for (UInt32 i = 0; i < count; ++i) {
        const AudioBuffer &buffer = buffers->mBuffers[i];
        if (!buffer.mData || buffer.mNumberChannels != (planar ? 1 : format.mChannelsPerFrame)) return 0;
        frames = std::min(frames, buffer.mDataByteSize / format.mBytesPerFrame);
    }
    return frames;
}

inline float ReadSample(const void *base, size_t index,
                         const AudioStreamBasicDescription &format) {
    const uint8_t *bytes = static_cast<const uint8_t *>(base);
    float sample = 0;
    if (format.mFormatFlags & kAudioFormatFlagIsFloat) {
        memcpy(&sample, bytes + index * sizeof(float), sizeof(sample));
    } else if (format.mBitsPerChannel == 16) {
        int16_t value;
        memcpy(&value, bytes + index * sizeof(value), sizeof(value));
        sample = static_cast<float>(value) / 32768.0f;
    } else {
        int32_t value;
        memcpy(&value, bytes + index * sizeof(value), sizeof(value));
        sample = static_cast<float>(static_cast<double>(value) / 2147483648.0);
    }
    return std::isfinite(sample) ? std::clamp(sample, -1.0f, 1.0f) : 0;
}

// Use channel 0 consistently. Summing opposite-phase stereo channels would
// erase real music; choosing a different channel per sample distorts the FFT.
inline float MonoSample(const AudioBufferList *buffers, UInt32 frame,
                         const AudioStreamBasicDescription &format) {
    bool planar = (format.mFormatFlags & kAudioFormatFlagIsNonInterleaved) != 0;
    size_t index = planar ? frame : static_cast<size_t>(frame) * format.mChannelsPerFrame;
    return ReadSample(buffers->mBuffers[0].mData, index, format);
}

} // namespace MNCapture
#endif
