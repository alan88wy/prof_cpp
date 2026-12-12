# Compiling for embedded ARM

## 1. Cross-compile with zero standard library runtime (-nostdlib -ffreestanding)
arm-none-eabi-g++ -std=c++23 -mcpu=cortex-m3 -mthumb -O2 \
    -fno-exceptions -fno-rtti -ffreestanding -nostdlib \
    -Wall -Wextra -Werror \
    -T linker.ld startup.cpp main.cpp -o firmware.elf

arm-none-eabi-g++ -std=c++23 -mcpu=cortex-m3 -mthumb -O2 -fno-exceptions -fno-rtti -ffreestanding -nostdlib -Wall -Wextra -Werror -T linker.ld startup.cpp main.cpp -o firmware.elf

## 2. Inspect the exact Flash & RAM footprint in bytes!
arm-none-eabi-size firmware.elf

## 3. Boot your firmware inside QEMU's ARM Cortex-M3 emulator!
qemu-system-arm -M lm3s6965evb -nographic -kernel firmware.elf
