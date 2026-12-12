#pragma once
#include <iostream>
#include <atomic>
#include "qefir.h"

template<typename T, size_t Size>
struct Frame {
    alignas(64) T data[Size];
};

//!!Size must be power of 2
template<typename T, size_t Size>
class SPSCQueue
{
public:
    bool push(const T& item)
    {
        auto next = (write_ + 1) & (Size - 1);
        if (next == read_)
            return false; // full

        buffer_[write_] = item;
        write_ = next;
        return true;
    }

    bool pop(T& item)
    {
        if (read_ == write_)
            return false; // empty

        item = buffer_[read_];
        read_ = (read_ + 1) & (Size - 1);
        return true;
    }

private:
    T buffer_[Size];
    alignas(64) std::atomic<size_t> write_{0};
    alignas(64) std::atomic<size_t> read_{0};
};

// DSP -> GUI analysis tap: one block of the 4-lane (x4) signal, interleaved per sample
// (data[sample * ANALYSIS_CHANNELS + lane]). Pushed by DspManager, drained by Gui.
constexpr size_t ANALYSIS_CHANNELS = 4;
constexpr size_t ANALYSIS_QUEUE_SIZE = 64;   // ~170 ms of blocks at 48 kHz / 128
using AnalysisFrame = Frame<float, ANALYSIS_CHANNELS * BLOCK_SIZE>;
extern SPSCQueue<AnalysisFrame, ANALYSIS_QUEUE_SIZE> analysisQ;
