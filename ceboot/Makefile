# ceboot - PS2CE loader: finds NK.BIN, loads it into RAM and starts the kernel.

EE_BIN = ceboot.elf

# IOP modules embedded into the ELF for USB mass storage (BDM stack).
IRX_MODULES = iomanX fileXio bdm bdmfs_fatfs usbd_mini usbmass_bd_mini
IRX_SOURCES = $(addprefix irx/,$(addsuffix _irx.c,$(IRX_MODULES)))
IRX_OBJS = $(IRX_SOURCES:.c=.o)

# Our own IOP module for sound (../iop/ps2snd), loaded from a file next to NK.BIN.
PS2SND_IRX = ../iop/ps2snd/ps2snd.irx

EE_OBJS = main.o console.o files.o binfile.o handoff.o pad.o sound.o $(IRX_OBJS)
EE_INCS = -I../common
EE_LIBS = -ldebug -lgraph -lpatches -lfileXio -lpad

all: $(EE_BIN) $(PS2SND_IRX)

# ps2ce.elf: the same loader with NK.BIN built in, one file for emulators
# without host: (Iris) and for USB sticks:  make ps2ce.elf NK_BIN=path/NK.BIN
NK_BIN ?= ../out/ce/NK.BIN

nk_bin.c: $(NK_BIN)
	bin2c $< $@ nk_bin

ps2ce.elf: $(EE_OBJS) nk_bin.o
	$(EE_CC) -T$(EE_LINKFILE) $(EE_OPTFLAGS) -o $@ $(EE_OBJS) nk_bin.o $(EE_LDFLAGS) $(EXTRA_LDFLAGS) $(EE_LIBS)

# The objects also depend on the headers, the shared boot protocol above all
# (ps2sdk's rules only know the .c files).
HEADERS = $(wildcard *.h) ../common/ps2ce_boot.h ../common/ee_sio.h ../common/ps2snd_proto.h
main.o console.o files.o binfile.o handoff.o pad.o sound.o: $(HEADERS)

irx/%_irx.c: $(PS2SDK)/iop/irx/%.irx
	@mkdir -p irx
	bin2c $< $@ $*_irx

$(PS2SND_IRX): ../iop/ps2snd/ps2snd.c ../iop/ps2snd/imports.lst ../iop/ps2snd/irx_imports.h ../common/ps2snd_proto.h
	$(MAKE) -C ../iop/ps2snd

# Keep the generated module sources between builds.
.SECONDARY: $(IRX_SOURCES)

clean:
	rm -f $(EE_BIN) $(EE_OBJS) ps2ce.elf nk_bin.c nk_bin.o
	rm -rf irx
	$(MAKE) -C ../iop/ps2snd clean

.PHONY: all clean

include $(PS2SDK)/samples/Makefile.pref
include $(PS2SDK)/samples/Makefile.eeglobal
