#pragma once
#include <iostream>
#include <atomic>

struct FFTFrame {
    alignas(64) float bins[1024];
};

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