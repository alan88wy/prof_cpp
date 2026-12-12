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

// C++17 portable cache-line size (64 bytes on x86-64 and most ARM64/Cortex-A cores)
#ifdef __cpp_lib_hardware_interference_size
    constexpr std::size_t kCacheLineSize = std::hardware_destructive_interference_size;
#else
    constexpr std::size_t kCacheLineSize = 64;
#endif

// Disable MSVC warning C4324 ("structure was padded due to alignment specifier")
// ONLY for this class, because padding between atomic indices is intentional.
#ifdef _MSC_VER
    #pragma warning(push)
    #pragma warning(disable : 4324)
#endif

template <typename T, std::size_t Capacity>
class SpscRingBuffer {
    // Hardware optimization: Power-of-two capacity lets us wrap indices using
    // a single-cycle bitwise AND (& kMask) instead of slow integer division (%).
    static_assert(std::has_single_bit(Capacity), "Capacity must be a power of two");
    static constexpr std::size_t kMask = Capacity - 1;

public:
    // =========================================================================
    // PRODUCER ONLY (e.g., Game Simulation Thread or Embedded DMA/UART ISR)
    // =========================================================================
    [[nodiscard]] bool try_push(const T& item) noexcept {
        // 1. RELAXED LOAD: Only the Producer ever modifies `write_idx_`, so our
        //    local CPU core already holds the freshest value. No barrier needed.
        const std::size_t write = write_idx_.load(std::memory_order_relaxed);

        // 2. ACQUIRE LOAD: Read `read_idx_` written by the Consumer core.
        //    `acquire` guarantees that any memory reads/writes the Consumer did
        //    BEFORE updating `read_idx_` are completely finished before we overwrite
        //    the slot below.
        const std::size_t read = read_idx_.load(std::memory_order_acquire);

        // Unsigned subtraction works seamlessly even when `write` wraps past SIZE_MAX
        if (write - read == Capacity) {
            return false; // Ring buffer is full
        }

        // Write payload into the ring slot (non-atomic plain memory store)
        buffer_[write & kMask] = item;

        // 3. RELEASE STORE: Publish the updated `write_idx_` to the Consumer.
        //    `release` acts as a one-way hardware fence (e.g., `dmb` / `stlr` on ARM):
        //    the CPU and compiler are forbidden from reordering `buffer_[...] = item`
        //    AFTER this store. If the Consumer sees `write + 1`, the data is guaranteed
        //    to be sitting safely in RAM/cache.
        write_idx_.store(write + 1, std::memory_order_release);
        return true;
    }

    // =========================================================================
    // CONSUMER ONLY (e.g., Audio Thread or Main Firmware Processing Loop)
    // =========================================================================
    [[nodiscard]] std::optional<T> try_pop() noexcept {
        // 1. RELAXED LOAD: Only the Consumer modifies `read_idx_`.
        const std::size_t read = read_idx_.load(std::memory_order_relaxed);

        // 2. ACQUIRE LOAD: Synchronizes with the Producer's `release` store above.
        //    Guarantees that if we observe the new `write_idx_`, the payload written
        //    into `buffer_[read & kMask]` is visible to this CPU core.
        const std::size_t write = write_idx_.load(std::memory_order_acquire);

        if (read == write) {
            return std::nullopt; // Ring buffer is empty
        }

        // Read payload out of the ring slot before freeing the slot
        T item = buffer_[read & kMask];

        // 3. RELEASE STORE: Tell the Producer this slot is now free to overwrite.
        //    Prevents the CPU from speculating/reordering `T item = buffer_[...]`
        //    AFTER `read_idx_` advances.
        read_idx_.store(read + 1, std::memory_order_release);
        return item;
    }

private:
    // Isolated on Cache Line #0 (Producer writes, Consumer reads)
    alignas(kCacheLineSize) std::atomic<std::size_t> write_idx_{0};

    // Isolated on Cache Line #1 (Consumer writes, Producer reads)
    alignas(kCacheLineSize) std::atomic<std::size_t> read_idx_{0};

    // Starts on Cache Line #2 (Payload storage)
    alignas(kCacheLineSize) std::array<T, Capacity> buffer_{};
};

#ifdef _MSC_VER
    #pragma warning(pop)
#endif

int main() {
    constexpr uint64_t kMessageCount = 5'000'000;
    SpscRingBuffer<uint64_t, 1024> queue;

    // Producer thread (simulates high-frequency sensor ISR or game logic thread)
    std::jthread producer([&queue] {
        for (uint64_t i = 1; i <= kMessageCount; ++i) {
            while (!queue.try_push(i)) {
                // Buffer full: spin until consumer frees a slot
            }
        }
    });

    // Consumer thread (simulates audio callback or main embedded event loop)
    uint64_t checksum = 0;
    uint64_t received = 0;
    while (received < kMessageCount) {
        if (auto val = queue.try_pop()) {
            checksum += *val;
            ++received;
        }
    }

    // Mathematical sum of 1..N = N * (N + 1) / 2
    constexpr uint64_t expected = kMessageCount * (kMessageCount + 1) / 2;
    std::printf("Transferred %llu items | Checksum: %llu (Expected: %llu) -> %s\n",
                received, checksum, expected, (checksum == expected ? "PASS" : "FAIL"));
    return 0;
}
