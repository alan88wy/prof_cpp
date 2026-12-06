
// Starter Verification File (src/main.cpp)

// Use this small test program to verify that C++23 (std::expected, std::span), strict warnings, and -fno-exceptions work properly on both compilers:

#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <expected>
#include <span>

enum class AllocError {
    OutOfMemory,
    InvalidAlignment
};

class LinearArena {
public:
    explicit constexpr LinearArena(std::span<std::byte> buffer) noexcept
        : buffer_(buffer) {}

    [[nodiscard]] constexpr auto allocate(std::size_t bytes) noexcept
        -> std::expected<std::byte*, AllocError> {
        if (offset_ + bytes > buffer_.size()) {
            return std::unexpected(AllocError::OutOfMemory);
        }
        std::byte* ptr = buffer_.data() + offset_;
        offset_ += bytes;
        return ptr;
    }

    constexpr void reset() noexcept { offset_ = 0; }

private:
    std::span<std::byte> buffer_;
    std::size_t offset_ = 0;
};

int main() {
    alignas(64) std::byte backing_memory[1024]{};
    LinearArena arena{backing_memory};

    auto result = arena.allocate(256);
    if (result) {
        std::printf("Allocated 256 bytes at %p\n", static_cast<void*>(*result));
    } else {
        std::printf("Allocation failed!\n");
    }

    return 0;
}

