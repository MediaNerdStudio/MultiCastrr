#pragma once
#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstddef>
#include <vector>

class AudioRing {
public:
    explicit AudioRing(size_t frames = 262144, int channels = 2) : capacity_(frames), channels_(channels), data_(frames * channels) {}
    size_t push(const float *input, size_t frames, int stride, int offset, float gain) {
        auto w = write_.load(std::memory_order_relaxed);
        auto r = read_.load(std::memory_order_acquire);
        size_t count = std::min(frames, capacity_ - (w - r));
        for (size_t f = 0; f < count; ++f)
            for (int c = 0; c < channels_; ++c)
                data_[((w + f) % capacity_) * channels_ + c] = input ? input[f * stride + offset + c] * gain : 0;
        write_.store(w + count, std::memory_order_release);
        return count;
    }
    size_t pop(float *output, size_t maxFrames) {
        auto r = read_.load(std::memory_order_relaxed);
        auto w = write_.load(std::memory_order_acquire);
        size_t count = std::min(maxFrames, w - r);
        for (size_t f = 0; f < count; ++f)
            for (int c = 0; c < channels_; ++c)
                output[f * channels_ + c] = data_[((r + f) % capacity_) * channels_ + c];
        read_.store(r + count, std::memory_order_release);
        return count;
    }
private:
    size_t capacity_;
    int channels_;
    std::vector<float> data_;
    alignas(64) std::atomic<size_t> write_{0};
    alignas(64) std::atomic<size_t> read_{0};
};
