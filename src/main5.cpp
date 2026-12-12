/*

   
Stage 4: Lock-Free SPSC Ring Buffer (Embedded DMA & Game Audio/Render)

Once you've seen the Release numbers, here is the final capstone from your roadmap—a Single-Producer, Single-Consumer (SPSC) Lock-Free Ring Buffer.

This exact data structure powers:

* Embedded Systems: An Interrupt Service Routine (ISR) or DMA controller pushing incoming UART/SPI/ADC sensor samples while the main loop consumes them without disabling interrupts (__disable_irq()).
* Game Engines: The main simulation thread pushing sound commands to the real-time audio thread (where locking a std::mutex can stall the OS scheduler and cause audible audio clicks).


Three Expert Systems Concepts in This Code

1. Acquire-Release Memory Ordering (memory_order_acquire / release): Instead of using expensive full memory barriers (std::memory_order_seq_cst), release on the store paired with acquire on the load creates a happens-before guarantee: on weak memory architectures like ARM Cortex-M / Apple Silicon, the CPU cannot reorder the buffer_[...] write after the index update.
2. Eliminating False Sharing (alignas(kCacheLineSize)): If write_idx_ and read_idx_ sit in the same 64-byte L1 cache line, Core 0 writing write_idx_ invalidates Core 1's cached copy of read_idx_ (cache-line bouncing). Separating them onto distinct 64-byte cache lines boosts multi-core throughput dramatically.
3. Power-of-Two Bitwise Wrapping (write & (Capacity - 1)): Because write_idx_ increments monotonically (wrapping safely on unsigned overflow since Capacity is a power of two), you never waste a slot distinguishing "full" from "empty" and avoid hardware integer division (%).



*/

#include <array>
#include <atomic>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <new>
#include <optional>
#include <thread>

// Fallback if standard library macro isn't defined on older targets
#ifdef __cpp_lib_hardware_interference_size
    constexpr std::size_t kCacheLineSize = std::hardware_destructive_interference_size;
#else
    constexpr std::size_t kCacheLineSize = 64;
#endif

template <typename T, std::size_t Capacity>
class SpscRingBuffer {
    // Power-of-two capacity lets us replace expensive modulo (%) with bitwise AND (&)
    static_assert(std::has_single_bit(Capacity), "Capacity must be a power of two");
    static constexpr std::size_t kMask = Capacity - 1;

public:
    // Called ONLY by the Producer thread / ISR
    [[nodiscard]] bool try_push(const T& item) noexcept {
        const std::size_t write = write_idx_.load(std::memory_order_relaxed);
        const std::size_t read  = read_idx_.load(std::memory_order_acquire);

        if (write - read == Capacity) {
            return false; // Buffer full
        }

        buffer_[write & kMask] = item;

        // Release guarantees buffer_[write & kMask] write is visible BEFORE write_idx_ updates
        write_idx_.store(write + 1, std::memory_order_release);
        return true;
    }

    // Called ONLY by the Consumer thread
    [[nodiscard]] std::optional<T> try_pop() noexcept {
        const std::size_t read  = read_idx_.load(std::memory_order_relaxed);
        const std::size_t write = write_idx_.load(std::memory_order_acquire);

        if (read == write) {
            return std::nullopt; // Buffer empty
        }

        T item = buffer_[read & kMask];

        // Release guarantees we finished reading the slot BEFORE freeing it for the producer
        read_idx_.store(read + 1, std::memory_order_release);
        return item;
    }

private:
    // Separate cache lines prevent "False Sharing" between producer and consumer CPU cores
    alignas(kCacheLineSize) std::atomic<std::size_t> write_idx_{0};
    alignas(kCacheLineSize) std::atomic<std::size_t> read_idx_{0};
    alignas(kCacheLineSize) std::array<T, Capacity> buffer_{};
};

int main() {
    constexpr uint64_t kMessageCount = 5'000'000;
    SpscRingBuffer<uint64_t, 1024> queue;

    // Producer thread (e.g., Game Logic / Sensor DMA)
    std::jthread producer([&queue] {
        for (uint64_t i = 1; i <= kMessageCount; ++i) {
            while (!queue.try_push(i)) {
                // Spin-wait (in real engines/RTOS, yield or sleep briefly on backpressure)
            }
        }
    });

    // Consumer thread (e.g., Audio Thread / Main Firmware Loop)
    uint64_t checksum = 0;
    uint64_t received = 0;
    while (received < kMessageCount) {
        if (auto val = queue.try_pop()) {
            checksum += *val;
            ++received;
        }
    }

    // Expected sum of 1..N = N * (N + 1) / 2
    constexpr uint64_t expected = kMessageCount * (kMessageCount + 1) / 2;
    std::printf("Transferred %llu items | Checksum: %llu (Expected: %llu) -> %s\n",
                received, checksum, expected, (checksum == expected ? "PASS" : "FAIL"));
    return 0;
}
