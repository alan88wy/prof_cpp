#include <cstdint>

extern "C" {
    extern uint32_t _estack;
    extern uint32_t _etext;
    extern uint32_t _sdata;
    extern uint32_t _edata;
    extern uint32_t _sbss;
    extern uint32_t _ebss;

    int main();
    void Reset_Handler();
    void Default_Handler();
    void SysTick_Handler(); // Hardware Timer ISR (Vector #15)
}

// ARM Cortex-M Vector Table placed at physical address 0x00000000
__attribute__((section(".isr_vector"), used))
const uintptr_t vector_table[16] = {
    reinterpret_cast<uintptr_t>(&_estack),         //  0: Initial Stack Pointer (MSP)
    reinterpret_cast<uintptr_t>(&Reset_Handler),   //  1: Reset
    reinterpret_cast<uintptr_t>(&Default_Handler), //  2: NMI
    reinterpret_cast<uintptr_t>(&Default_Handler), //  3: HardFault
    reinterpret_cast<uintptr_t>(&Default_Handler), //  4: MemManage
    reinterpret_cast<uintptr_t>(&Default_Handler), //  5: BusFault
    reinterpret_cast<uintptr_t>(&Default_Handler), //  6: UsageFault
    0, 0, 0, 0,                                    //  7..10: Reserved
    reinterpret_cast<uintptr_t>(&Default_Handler), // 11: SVCall
    reinterpret_cast<uintptr_t>(&Default_Handler), // 12: DebugMonitor
    0,                                             // 13: Reserved
    reinterpret_cast<uintptr_t>(&Default_Handler), // 14: PendSV
    reinterpret_cast<uintptr_t>(&SysTick_Handler), // 15: SysTick Hardware Timer ISR!
};

extern "C" void Reset_Handler() {
    uint32_t* src = &_etext;
    uint32_t* dst = &_sdata;
    while (dst < &_edata) {
        *dst++ = *src++;
    }

    dst = &_sbss;
    while (dst < &_ebss) {
        *dst++ = 0;
    }

    main();

    while (true) {
        __asm__ volatile("wfi");
    }
}

extern "C" void Default_Handler() {
    while (true) {
        __asm__ volatile("bkpt #0");
    }
}
