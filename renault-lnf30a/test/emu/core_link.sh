cd /d/Repos/car/android-radio/canbox-n32l406-rebuild; S=C:/Users/latonita/AppData/Local/Temp/claude/s/729910691349/scratchpad; W=$S/core_o; mkdir -p $W; rm -f $W/*.o; B=D:/IDE/arm-none-eabi-gcc/bin/arm-none-eabi
F="-mcpu=cortex-m4 -mthumb -mfloat-abi=soft -Os -ffreestanding -fno-common -ffunction-sections -fdata-sections -fno-builtin -fno-strict-aliasing -Wall -Wextra -Irenault-lnf30a/app/include -Irenault-lnf30a/app/hal -Irenault-lnf30a/app/services -Irenault-lnf30a/app/logic"
X="-std=c++17 -fno-exceptions -fno-rtti -fno-threadsafe-statics -fno-use-cxa-atexit -fno-unwind-tables -fno-asynchronous-unwind-tables"
for f in renault-lnf30a/app/*/*.c renault-lnf30a/app/*/*.S; do $B-gcc $F -std=gnu11 -c $f -o $W/$(basename $f).o || echo FAIL $f; done
for f in renault-lnf30a/app/{services,logic}/*.cpp; do $B-g++ $X $F -c $f -o $W/$(basename $f).o || echo FAIL $f; done
$B-g++ -mcpu=cortex-m4 -mthumb -c $S/stub.cpp -o $S/core_stub.o
$B-gcc -mcpu=cortex-m4 -mthumb -mfloat-abi=soft -nostdlib -nostartfiles -T renault-lnf30a/app/linker/app.ld -Wl,--no-warn-rwx-segments $GC $W/*.o $1 -o $S/core.elf 2>&1 | grep -E "undefined|multiple" | cut -c1-250
