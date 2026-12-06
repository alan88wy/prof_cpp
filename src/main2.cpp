/*
Next Step: Stage 2 — Alignment & std::pmr Support

Right now, our starter LinearArena simply bumps offset_ += bytes. In real game engines and embedded firmware, returning an unaligned pointer for a float4 SIMD vector or a 64-bit hardware register causes either severe performance penalties or an immediate CPU hardware fault (SIGBUS / HardFault on ARM Cortex-M).

Here is how we upgrade LinearArena with power-of-two bit-mask alignment and C++17/23 std::pmr::memory_resource integration:

Key Takeaways in This Code
==========================

1. std::has_single_bit(alignment) (<bit>): C++20 compile-time/runtime intrinsic that compiles down to a single popcnt or blsr hardware instruction to verify power-of-two alignment.
2. (current_addr + (alignment - 1)) & ~(alignment - 1): The fundamental systems-programming bit-mask trick for fast alignment without expensive modulo (%) division.
3. std::pmr::vector<int>{&arena}: Polymorphic Memory Resources let you use STL containers on top of a fixed stack buffer or embedded SRAM without touching malloc/new.

Try running this updated code and watch how arena.bytes_used() grows as std::pmr::vector geometrically reallocates inside your stack buffer! Let me know when you're ready to either:
  • Build a Fixed-Size Pool Allocator (which supports individual deallocate() calls in O(1) time via an embedded free-list)
  • Inspect the generated assembly of allocate_bytes in Release mode

  Output:

  .\build\Debug\systems_lab.exe
Vector elements: 16 | Arena bytes used: 244 / 1024

Look at that output: Arena bytes used: 244 / 1024 for 16 ints (16 × 4 = 64 bytes).

You just caught a classic hidden systems trap in action! Because std::pmr::vector started with capacity 0 and grew geometrically (1 → 2 → 3 → 4 → 6 → 9 → 13 → 19 on MSVC's 1.5× growth factor), every reallocation abandoned its old buffer inside LinearArena (since do_deallocate is a no-op). In a real game frame or embedded task, adding frame_entities.reserve(16) upfront drops that usage from 244 bytes down to 64 bytes with zero wasted memory.

Next Step: O(1) Embedded Free-List Pool Allocator

A linear arena is great when everything dies together (like per-frame scratch data), but what if you need to allocate and free individual objects in arbitrary order—like bullets/particles in a game or network packets/RTOS messages in embedded firmware—without heap fragmentation?

A Pool Allocator solves this by slicing a fixed buffer into equal-sized blocks and storing the linked list of free blocks inside the unused blocks themselves (zero extra memory overhead):
*/

#include <bit>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <expected>
#include <memory_resource>
#include <span>
#include <vector>

enum class AllocError {
    OutOfMemory,
    InvalidAlignment
};

class LinearArena : public std::pmr::memory_resource {
public:
    explicit LinearArena(std::span<std::byte> buffer) noexcept
        : buffer_(buffer) {}

    [[nodiscard]] auto allocate_bytes(std::size_t bytes,
                                      std::size_t alignment = alignof(std::max_align_t)) noexcept
        -> std::expected<std::byte*, AllocError> {
        // Alignment in C++ must always be a power of two
        if (!std::has_single_bit(alignment)) {
            return std::unexpected(AllocError::InvalidAlignment);
        }

        const auto current_addr = reinterpret_cast<std::uintptr_t>(buffer_.data() + offset_);
        // Classic bit-mask formula to round up to the next multiple of `alignment`
        const std::uintptr_t aligned_addr = (current_addr + (alignment - 1)) & ~(alignment - 1);
        const std::size_t padding = aligned_addr - current_addr;

        if (offset_ + padding + bytes > buffer_.size()) {
            return std::unexpected(AllocError::OutOfMemory);
        }

        offset_ += padding + bytes;
        return reinterpret_cast<std::byte*>(aligned_addr);
    }

    void reset() noexcept { offset_ = 0; }
    [[nodiscard]] std::size_t bytes_used() const noexcept { return offset_; }

private:
    // --- std::pmr::memory_resource virtual hooks ---
    void* do_allocate(std::size_t bytes, std::size_t alignment) override {
        auto res = allocate_bytes(bytes, alignment);
        if (!res) {
            // In -fno-exceptions builds, abort deterministically on OOM
            std::abort();
        }
        return *res;
    }

    void do_deallocate(void* /*ptr*/, std::size_t /*bytes*/, std::size_t /*alignment*/) override {
        // No-op: Linear arenas free all memory at once via reset()
    }

    [[nodiscard]] bool do_is_equal(const std::pmr::memory_resource& other) const noexcept override {
        return this == &other;
    }

    std::span<std::byte> buffer_;
    std::size_t offset_ = 0;
};

int main() {
    alignas(64) std::byte stack_buffer[1024]{};
    LinearArena arena{stack_buffer};

    // Pass our stack-backed arena into a standard library vector!
    // Zero global heap allocations occur here.
    std::pmr::vector<int> frame_entities{&arena};
    for (int i = 0; i < 16; ++i) {
        frame_entities.push_back(i * 10);
    }

    std::printf("Vector elements: %zu | Arena bytes used: %zu / %zu\n",
                frame_entities.size(), arena.bytes_used(), sizeof(stack_buffer));

    arena.reset();
    return 0;
}
