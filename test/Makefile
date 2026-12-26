# 32-bit Linux build, uses libpng and zlib from nxdk
NXDK_DIR ?= $(HOME)/Documenti/nxdk
P = $(NXDK_DIR)/lib/libpng/libpng
Z = $(NXDK_DIR)/lib/zlib/zlib
B ?= build
CC = gcc
CFLAGS = -m32 -O2 -g -Wall -Wextra $(EXTRA)
PNG = $(addprefix $(B)/p_,png.o pngerror.o pngget.o pngmem.o pngpread.o pngread.o pngrio.o pngrtran.o pngrutil.o pngset.o pngtrans.o pngwio.o pngwrite.o pngwtran.o pngwutil.o)
ZL = $(addprefix $(B)/z_,adler32.o crc32.o deflate.o inffast.o inflate.o inftrees.o trees.o zutil.o compress.o uncompr.o)
REN = -Drpng_get_info=c_get_info -Drpng_decode_linear=c_decode_linear -Drpng_decode_swizzled=c_decode_swizzled
all: $(B)/test $(B)/paeth
$(B)/test: test.c $(B)/rpng.o $(B)/rpng_c.o $(B)/x86.o $(PNG) $(ZL)
	$(CC) $(CFLAGS) -I$(P) -I$(P)/.. -I$(Z) $^ -o $@ -lm -no-pie -Wno-clobbered
$(B)/paeth: paeth.c $(B)/x86.o
	$(CC) $(CFLAGS) $^ -o $@ -no-pie
$(B)/rpng.o: ../src/rpng.c ../src/rpng.h | $(B)
	$(CC) $(CFLAGS) -std=c89 -pedantic -c $< -o $@
$(B)/rpng_c.o: ../src/rpng.c ../src/rpng.h | $(B)
	$(CC) $(CFLAGS) $(SAN) -std=c89 -pedantic -DRPNG_NO_ASM $(REN) -c $< -o $@
$(B)/x86.o: ../src/rpng_x86.asm | $(B)
	nasm -f elf32 -DELF $< -o $@
$(B)/p_%.o: $(P)/%.c | $(B)
	$(CC) -m32 -O2 -w -I$(P)/.. -I$(P) -I$(Z) -c $< -o $@
$(B)/z_%.o: $(Z)/%.c | $(B)
	$(CC) -m32 -O2 -w -c $< -o $@
$(B):
	mkdir -p $@
clean:
	rm -rf $(B)
