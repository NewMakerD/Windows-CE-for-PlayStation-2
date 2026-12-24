# PS2CE stage 1: the loader (ceboot.elf) and a test kernel packed as NK.BIN.
# From Windows run build.cmd; inside WSL run:  . ~/.ps2dev-env.sh && make

PYTHON ?= python3
OUT := out

.PHONY: all ceboot testkernel ps2ce clean

all: ceboot testkernel

ceboot:
	$(MAKE) -C ceboot
	@mkdir -p $(OUT)
	cp ceboot/ceboot.elf $(OUT)/ceboot.elf
	cp iop/ps2snd/ps2snd.irx $(OUT)/PS2SND.IRX

# The loader with the Windows CE image built in (needs out/ce/NK.BIN from pb-build.cmd).
ps2ce: ceboot
	$(MAKE) -C ceboot ps2ce.elf NK_BIN=$(abspath $(OUT)/ce/NK.BIN)
	cp ceboot/ps2ce.elf $(OUT)/ce/ps2ce.elf

testkernel:
	$(MAKE) -C testkernel
	@mkdir -p $(OUT)
	$(PYTHON) tools/mkbin.py build testkernel/testkernel.elf $(OUT)/NK.BIN
	$(PYTHON) tools/mkbin.py dump $(OUT)/NK.BIN

clean:
	$(MAKE) -C ceboot clean
	$(MAKE) -C testkernel clean
	rm -rf $(OUT)
