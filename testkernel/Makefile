# PS2CE test kernel: a bare-metal stand-in for the Windows CE kernel.
# The top-level Makefile packs testkernel.elf into NK.BIN with tools/mkbin.py.

PREFIX ?= mips64r5900el-ps2-elf-
CC := $(PREFIX)gcc

TARGET := testkernel.elf
OBJS := start.o main.o

CFLAGS := -O2 -G0 -Wall -ffreestanding -fno-builtin -fno-pic -mno-abicalls \
          -fno-tree-loop-distribute-patterns -I../common
ASFLAGS := -G0 -fno-pic -mno-abicalls -I../common
LDFLAGS := -nostdlib -nostartfiles -T testkernel.ld -Wl,-Map,testkernel.map

all: $(TARGET)

# The shared headers (boot protocol, EE SIO) are part of every object.
$(OBJS): ../common/ps2ce_boot.h ../common/ee_sio.h

$(TARGET): $(OBJS) testkernel.ld
	$(CC) $(CFLAGS) $(LDFLAGS) -o $@ $(OBJS) -lgcc

%.o: %.c
	$(CC) $(CFLAGS) -c $< -o $@

%.o: %.S
	$(CC) $(ASFLAGS) -c $< -o $@

clean:
	rm -f $(TARGET) $(OBJS) testkernel.map

.PHONY: all clean
