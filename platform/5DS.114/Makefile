MODEL = 5DS
FW_VERSION = 114

TOP_DIR = ../..

AUTOEXEC_BASE = 0x800000
FIR_BASE = 0x800120

#UPDATE_NAME_FIR = LOG_5DS.FIR

#dummy-master-fir: dummy-master.o
#	$(call build,LD,$(LD) \
#		-o $@ \
#		-nostdlib \
#		-e _start \
#		-Ttext 0x40800120 \
#		$^ \
#	);
#
#clean:: 
#	$(call rm_files, $(UPDATE_NAME_FIR) *.bin dummy-master-fir)
#
#build_fir: autoexec-fir.bin dummy-master-fir.bin
#	python ../../../dumper/build_fir7.py -r -s autoexec-fir.bin -m dummy-master-fir.bin ../../../dumper/$(CANON_FIR) $(UPDATE_NAME_FIR)

#CANON_FIR = 5DS0114.FIR
FIRMWARE_ID = 0x80000401
MAIN_FIRMWARE_ADDR = 0xFE0A0000

# user_mem_start from cstart struct. Align to 0x10 up
RESTARTSTART = 0x1cc400

# Cortex R4
CFLAGS_PLATFORM += -mlong-calls
PLATFORM_ARCH = armv7-r

ML_BOOT_OBJ = boot-d678.o

# function_overrides.c is not picked up automatically - it must be listed here,
# exactly like 750D.110 / 7D2.112 / 1300D.110 do.  Without this line the file is
# silently ignored and the symbols it provides (shamem_read,
# winsys_bmp_dirty_bit_neg, LoadCalendarFromRTC, fsuDecodePartitionTable,
# _EngDrvOut, _engio_write) show up as undefined at link time.
ML_SRC_EXTRA_OBJS += $(BUILD_DIR)/function_overrides.o

include ../Makefile

# --- local build workaround ---------------------------------------------------
# The stock rule builds build_tools/xor_chk.c with the *host* gcc.  This build
# machine has no x86 C compiler at all (no gcc / cc / clang / mingw, and tcc
# only produces libtccx.o), so that step dies with
#     process_begin: CreateProcess(NULL, gcc ../../build_tools/xor_chk.c ...) failed
# Two parts to the fix: satisfy the xor_chk dependency with an inert target, and
# run the Python re-implementation for the actual checksum fixup.
# Remove this block on a machine that does have a host compiler.
$(BUILD_DIR)/xor_chk:
	@echo "[xor_chk] no host C compiler here - using the Python implementation"
	@touch $@

$(BUILD_DIR)/autoexec.bin: $(BUILD_DIR)/autoexec
	$(OBJCOPY) -O binary $< $@
	python ../../build_tools/xor_chk.py $@

.DEFAULT_GOAL := $(BUILD_DIR)/cam_complete
