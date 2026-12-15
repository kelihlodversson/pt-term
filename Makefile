.DEFAULT_GOAL := all
.DELETE_ON_ERROR:

TARGET ?= x32
HOST_CC ?= cc
PYTHON ?= python3
GEM_SDK ?= build/sdk/$(TARGET)

TRIPLE_m68k := m68k-unknown-ptos-prgelf
TRIPLE_arm := arm-unknown-ptos-elf
TRIPLE_x32 := x86_64-unknown-ptos-elfx32

ABI_m68k := -m68020-60
ABI_arm := -march=armv7-a -marm -mfpu=vfpv3-d16 -mfloat-abi=hard
ABI_x32 := -mx32

RUNTIME_m68k := M68K
RUNTIME_arm := ARM
RUNTIME_x32 := X32
INTERPRETER := /GEMSYS/LIB/$(RUNTIME_$(TARGET))/LD.SO

ELF_m68k := -Wl,-Ttext-segment=0x401000,-z,max-page-size=4096,-z,common-page-size=4096
ELF_arm := -Wl,-Ttext-segment=0x401000
ELF_x32 := -Wl,-Ttext-segment=0x400000

ifeq ($(TRIPLE_$(TARGET)),)
$(error Unknown TARGET '$(TARGET)'. Choose m68k, arm or x32)
endif

CROSS_COMPILE ?= $(TRIPLE_$(TARGET))-
TARGET_CC := $(CROSS_COMPILE)gcc
TARGET_READELF := $(CROSS_COMPILE)readelf
WARNINGS := -std=c11 -Wall -Wextra -Wpedantic -Werror

VTERM_VERSION := 0.3.3
VTERM_SOURCE := build/deps/libvterm-$(VTERM_VERSION)
VTERM_READY := $(VTERM_SOURCE)/.ready
VTERM_NAMES := encoding keyboard mouse parser pen screen state unicode vterm
VTERM_HOST := $(VTERM_NAMES:%=build/host/vterm/%.o)
VTERM_NATIVE := $(VTERM_NAMES:%=build/$(TARGET)/vterm/%.o)
VTERM_HEADERS := -I"$(VTERM_SOURCE)/include"
VTERM_FLAGS := -std=c99 -O2 $(VTERM_HEADERS)

SOURCES := src/main.c src/terminal.c
AES_SOURCES := src/aes_app.c src/aes_loop.c src/native_pty.c src/vdi_terminal.c
AES_HEADERS := src/aes_app.h src/aes_loop.h src/av_start.h src/native_pty.h src/terminal.h src/vdi_terminal.h
GEM_LIB := $(GEM_SDK)/lib
GEM_HEADERS := -isystem "$(GEM_SDK)/include"
GEM_CRT := $(GEM_LIB)/elfcrt0.o
GEM_INPUTS := $(GEM_CRT) $(addprefix $(GEM_LIB)/,libaes.so libvdi.so libc.so) \
              $(wildcard $(GEM_SDK)/include/*.h)
RESOURCE := build/resources/PTTERM.RSC
NATIVE_PROGRAM := build/$(TARGET)/PTTERM.PRG
NATIVE_HELPER := build/$(TARGET)/PTCALL.APP
NATIVE_AES_TEST := build/$(TARGET)/TESTAES.PRG
HOST_PROGRAM := build/host/pt-term
HOST_TEST := build/host/test-terminal
HOST_PTY_TEST := build/host/test-pty
STAGE := dist/$(TARGET)

.PHONY: all check test stage clean
all: $(NATIVE_PROGRAM) $(NATIVE_HELPER)

$(VTERM_READY): tools/fetch-libvterm.sh vendor/libvterm-bounds.patch Makefile
	sh tools/fetch-libvterm.sh "$(VTERM_VERSION)" "$(VTERM_SOURCE)"

build/$(TARGET)/vterm/%.o: $(VTERM_READY)
	mkdir -p "$(@D)"
	$(TARGET_CC) $(CPPFLAGS) $(CFLAGS) $(ABI_$(TARGET)) $(VTERM_FLAGS) -fPIC \
	    -c "$(VTERM_SOURCE)/src/$*.c" -o "$@"

build/host/vterm/%.o: $(VTERM_READY)
	mkdir -p "$(@D)"
	$(HOST_CC) $(HOST_CFLAGS) $(VTERM_FLAGS) -c "$(VTERM_SOURCE)/src/$*.c" -o "$@"

$(NATIVE_PROGRAM): $(SOURCES) src/terminal.h $(VTERM_NATIVE)
$(NATIVE_AES_TEST): tests/aes-native.c src/terminal.c $(VTERM_NATIVE)
$(NATIVE_PROGRAM) $(NATIVE_AES_TEST): $(AES_SOURCES) $(AES_HEADERS)
$(NATIVE_HELPER): src/ptcall.c src/aes_loop.c src/aes_loop.h src/av_start.h
$(NATIVE_PROGRAM) $(NATIVE_AES_TEST): VDI_LINK := -lvdi

$(NATIVE_PROGRAM) $(NATIVE_AES_TEST) $(NATIVE_HELPER): $(GEM_INPUTS) Makefile
	mkdir -p "$(@D)"
	$(TARGET_CC) $(CPPFLAGS) $(CFLAGS) $(WARNINGS) $(ABI_$(TARGET)) \
	    $(GEM_HEADERS) $(VTERM_HEADERS) -Isrc -fPIC -DPTTERM_NATIVE_GEM \
	    $(LDFLAGS) $(ELF_$(TARGET)) -nostdlib -no-pie \
	    -Wl,--hash-style=sysv,-z,now,-e,_start,-z,noexecstack,--dynamic-linker,$(INTERPRETER) \
	    -L"$(GEM_LIB)" -Wl,-rpath-link,"$(GEM_LIB)" \
	    -o "$@" "$(GEM_CRT)" $(filter-out $(GEM_CRT),$(filter %.c %.o,$^)) -laes $(VDI_LINK) -lc -lgcc $(LDLIBS)

$(GEM_CRT) $(GEM_LIB)/libaes.so $(GEM_LIB)/libvdi.so $(GEM_LIB)/libc.so:
	@echo "Missing $@. Set GEM_SDK to an installed pTOS GEM development prefix." >&2
	@exit 1

$(RESOURCE): resources/build-rsc.py
	mkdir -p "$(@D)"
	$(PYTHON) "$<" "$@"

$(HOST_PROGRAM): $(SOURCES) src/terminal.h $(VTERM_HOST) Makefile
	mkdir -p "$(@D)"
	$(HOST_CC) $(HOST_CFLAGS) $(WARNINGS) $(VTERM_HEADERS) -o "$@" $(SOURCES) $(VTERM_HOST)

$(HOST_TEST): tests/terminal.c src/terminal.c src/terminal.h $(VTERM_HOST) Makefile
	mkdir -p "$(@D)"
	$(HOST_CC) $(HOST_CFLAGS) $(WARNINGS) $(VTERM_HEADERS) -Isrc -o "$@" \
	    tests/terminal.c src/terminal.c $(VTERM_HOST)

$(HOST_PTY_TEST): tests/pty.c src/pty.c src/pty.h src/terminal.c src/terminal.h $(VTERM_HOST) Makefile
	mkdir -p "$(@D)"
	$(HOST_CC) $(HOST_CFLAGS) $(WARNINGS) $(VTERM_HEADERS) -Isrc -o "$@" \
	    tests/pty.c src/pty.c src/terminal.c $(VTERM_HOST)

check: $(NATIVE_PROGRAM) $(NATIVE_HELPER)
	$(TARGET_CC) $(ABI_$(TARGET)) $(WARNINGS) $(GEM_HEADERS) -fsyntax-only tests/gem-headers.c
	$(TARGET_CC) $(ABI_$(TARGET)) $(WARNINGS) $(GEM_HEADERS) -DVDI_HEADER_FIRST \
	    -fsyntax-only tests/gem-headers.c
	sh tests/check-elf.sh "$(TARGET)" "$(TARGET_READELF)" "$(NATIVE_PROGRAM)" "$(INTERPRETER)" libaes.so libvdi.so libc.so
	sh tests/check-elf.sh "$(TARGET)" "$(TARGET_READELF)" "$(NATIVE_HELPER)" "$(INTERPRETER)" libaes.so libc.so

test: $(HOST_PROGRAM) $(HOST_TEST) $(HOST_PTY_TEST)
	output=$$("$(HOST_PROGRAM)") && test "$$output" = 'pt/Term SDK build probe'
	"$(HOST_TEST)"
	"$(HOST_PTY_TEST)"

stage: $(STAGE)/PTTERM.PRG $(STAGE)/PTCALL.APP $(STAGE)/PTTERM.RSC $(STAGE)/LICENSE $(STAGE)/VTERM.LIC

$(STAGE)/PTTERM.PRG: $(NATIVE_PROGRAM)
	install -d "$(@D)"
	install -m 755 "$<" "$@"

$(STAGE)/PTCALL.APP: $(NATIVE_HELPER)
	install -d "$(@D)"
	install -m 755 "$<" "$@"

$(STAGE)/PTTERM.RSC: $(RESOURCE)
	install -d "$(@D)"
	install -m 644 "$<" "$@"

$(STAGE)/LICENSE: LICENSE
	install -d "$(@D)"
	install -m 644 "$<" "$@"

$(STAGE)/VTERM.LIC: $(VTERM_READY)
	install -d "$(@D)"
	install -m 644 "$(VTERM_SOURCE)/LICENSE" "$@"

clean:
	rm -rf build dist
