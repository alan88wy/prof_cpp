#include <array>
#include <atomic>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string_view>

// ============================================================================
// 1. Zero-Overhead MMIO Register Template
// ============================================================================
template <uintptr_t Address, typename RegType = uint32_t>
struct MmioRegister {
    static RegType read() noexcept {
        return *reinterpret_cast<volatile RegType*>(Address);
    }
    static void write(RegType value) noexcept {
        *reinterpret_cast<volatile RegType*>(Address) = value;
    }
};

// ============================================================================
// 2. UART0 Driver (LM3S6965)
// ============================================================================
namespace Uart0 {
    constexpr uintptr_t kBaseAddr = 0x4000C000;
    using DataReg = MmioRegister<kBaseAddr + 0x00, uint32_t>;
    using FlagReg = MmioRegister<kBaseAddr + 0x18, uint32_t>;
    constexpr uint32_t kTxFifoFullBit = (1u << 5);

    void put_char(char c) noexcept {
        while ((FlagReg::read() & kTxFifoFullBit) != 0) {}
        DataReg::write(static_cast<uint32_t>(c));
    }

    void print(std::string_view msg) noexcept {
        for (char c : msg) {
            put_char(c);
        }
    }

    void print_u32(uint32_t val) noexcept {
        char buf[10];
        int i = 0;
        if (val == 0) {
            put_char('0');
            return;
        }
        while (val > 0) {
            buf[i++] = static_cast<char>('0' + (val % 10));
            val /= 10;
        }
        while (i > 0) {
            put_char(buf[--i]);
        }
    }
}

// ============================================================================
// 3. ARM Cortex-M System Control Space: SysTick Hardware Timer (0xE000E010)
// ============================================================================
namespace SysTick {
    using ControlReg = MmioRegister<0xE000E010, uint32_t>; // SYST_CSR
    using ReloadReg  = MmioRegister<0xE000E014, uint32_t>; // SYST_RVR
    using CurrentReg = MmioRegister<0xE000E018, uint32_t>; // SYST_CVR

    // Bit 0: Enable counter | Bit 1: Enable SysTick exception | Bit 2: Core clock source
    constexpr uint32_t kEnableFlag    = (1u << 0);
    constexpr uint32_t kTickIntFlag   = (1u << 1);
    constexpr uint32_t kClkSourceFlag = (1u << 2);

    void init(uint32_t reload_ticks) noexcept {
        ControlReg::write(0);               // Disable timer during setup
        ReloadReg::write(reload_ticks - 1); // Set countdown period
        CurrentReg::write(0);               // Clear current counter
        ControlReg::write(kEnableFlag | kTickIntFlag | kClkSourceFlag);
    }
}

// ============================================================================
// 4. Bare-Metal SPSC Lock-Free Ring Buffer (32-bit indices for Cortex-M3)
// ============================================================================
template <typename T, std::size_t Capacity>
class SpscRingBuffer {
    static_assert(std::has_single_bit(Capacity), "Capacity must be a power of two");
    static constexpr uint32_t kMask = static_cast<uint32_t>(Capacity - 1);

public:
    // Called inside Hardware ISR (Producer)
    [[nodiscard]] bool try_push(const T& item) noexcept {
        const uint32_t write = write_idx_.load(std::memory_order_relaxed);
        const uint32_t read  = read_idx_.load(std::memory_order_acquire);

        if (write - read == Capacity) {
            return false;
        }

        buffer_[write & kMask] = item;
        write_idx_.store(write + 1, std::memory_order_release);
        return true;
    }

    // Called inside main() loop (Consumer)
    [[nodiscard]] std::optional<T> try_pop() noexcept {
        const uint32_t read  = read_idx_.load(std::memory_order_relaxed);
        const uint32_t write = write_idx_.load(std::memory_order_acquire);

        if (read == write) {
            return std::nullopt;
        }

        T item = buffer_[read & kMask];
        read_idx_.store(read + 1, std::memory_order_release);
        return item;
    }

private:
    std::atomic<uint32_t> write_idx_{0};
    std::atomic<uint32_t> read_idx_{0};
    std::array<T, Capacity> buffer_{};
};

// Shared lock-free channel between SysTick ISR and main()
SpscRingBuffer<uint32_t, 16> g_tick_queue;

// ============================================================================
// 5. Hardware Interrupt Service Routine (Called asynchronously by silicon)
// ============================================================================
extern "C" void SysTick_Handler() {
    static uint32_t tick_count = 0;
    ++tick_count;
    // Push tick timestamp to main loop without disabling interrupts!
    (void)g_tick_queue.try_push(tick_count);
}

int main() {
    Uart0::print("Booting Cortex-M3 Real-Time ISR + Lock-Free Queue Demo...\r\n");

    // Configure SysTick timer to fire periodically (12 MHz / 6,000,000 = ~0.5s per tick)
    SysTick::init(6'000'000);

    // Enable global interrupts in CPU PRIMASK register
    __asm__ volatile("cpsie i");

    while (true) {
        if (auto tick = g_tick_queue.try_pop()) {
            Uart0::print("[Main Loop] Received ISR Tick #");
            Uart0::print_u32(*tick);
            Uart0::print("\r\n");
        } else {
            // Sleep CPU core until next hardware interrupt fires (zero wasted power!)
            __asm__ volatile("wfi");
        }
    }
}
