# ps2snd.irx - sound for Windows CE: SPU2 core 1 plays a ring in IOP RAM that
# the kernel fills over SIF DMA (ps2snd.c, ../../common/ps2snd_proto.h).
# ceboot embeds the module (bin2c) and starts it before the kernel.

IOP_BIN = ps2snd.irx
IOP_OBJS = ps2snd.o imports.o
IOP_INCS += -I../../common
IOP_CFLAGS += -Wall

all: $(IOP_BIN)

obj/ps2snd.o: ../../common/ps2snd_proto.h irx_imports.h

clean:
	rm -f $(IOP_BIN) $(IOP_OBJS)

.PHONY: all clean

include $(PS2SDK)/samples/Makefile.pref
include $(PS2SDK)/samples/Makefile.iopglobal
