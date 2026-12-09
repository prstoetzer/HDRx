// Single-producer / single-consumer ring buffer.
#pragma once

#include <algorithm>
#include <atomic>
#include <cstddef>
#include <cstring>
#include <vector>

namespace hdrx {

template <typename T>
class SpscRing {
public:
    explicit SpscRing(size_t min_capacity = 1024) { reset_capacity(min_capacity); }

    // Not thread safe: call only while neither side is active.
    void reset_capacity(size_t min_capacity)
    {
        size_t cap = 1;
        while (cap < min_capacity) cap <<= 1;
        buf_.assign(cap, T{});
        mask_ = cap - 1;
        head_.store(0);
        tail_.store(0);
    }

    size_t capacity() const { return mask_ + 1; }
    size_t available() const { return head_.load(std::memory_order_acquire) - tail_.load(std::memory_order_acquire); }
    size_t space() const { return capacity() - available(); }

    // Producer side. Writes as much as fits; returns the count written.
    size_t write(const T *data, size_t n)
    {
        size_t head = head_.load(std::memory_order_relaxed);
        size_t tail = tail_.load(std::memory_order_acquire);
        size_t room = capacity() - (head - tail);
        n = std::min(n, room);
        size_t idx = head & mask_;
        size_t first = std::min(n, capacity() - idx);
        std::copy(data, data + first, buf_.begin() + idx);
        std::copy(data + first, data + n, buf_.begin());
        head_.store(head + n, std::memory_order_release);
        return n;
    }

    // Consumer side.
    size_t read(T *data, size_t n)
    {
        size_t tail = tail_.load(std::memory_order_relaxed);
        size_t head = head_.load(std::memory_order_acquire);
        n = std::min(n, head - tail);
        size_t idx = tail & mask_;
        size_t first = std::min(n, capacity() - idx);
        std::copy(buf_.begin() + idx, buf_.begin() + idx + first, data);
        std::copy(buf_.begin(), buf_.begin() + (n - first), data + first);
        tail_.store(tail + n, std::memory_order_release);
        return n;
    }

    // Consumer side: drop up to n items.
    size_t skip(size_t n)
    {
        size_t tail = tail_.load(std::memory_order_relaxed);
        size_t head = head_.load(std::memory_order_acquire);
        n = std::min(n, head - tail);
        tail_.store(tail + n, std::memory_order_release);
        return n;
    }

    // Consumer side: drop everything currently queued.
    void discard_all() { tail_.store(head_.load(std::memory_order_acquire), std::memory_order_release); }

private:
    std::vector<T> buf_;
    size_t mask_ = 0;
    alignas(64) std::atomic<size_t> head_{0};
    alignas(64) std::atomic<size_t> tail_{0};
};

}  // namespace hdrx
