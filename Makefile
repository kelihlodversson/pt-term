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

SOURCES := src/main.c
GEM_LIB := $(GEM_SDK)/lib
GEM_HEADERS := -isystem "$(GEM_SDK)/include"
GEM_CRT := $(GEM_LIB)/elfcrt0.o
GEM_INPUTS := $(GEM_CRT) $(addprefix $(GEM_LIB)/,libaes.so libvdi.so libc.so) \
              $(wildcard $(GEM_SDK)/include/*.h)
RESOURCE := build/resources/PTTERM.RSC
NATIVE_PROGRAM := build/$(TARGET)/PTTERM.TOS
HOST_PROGRAM := build/host/pt-term
STAGE := dist/$(TARGET)

.PHONY: all check test stage clean
all: $(NATIVE_PROGRAM)

$(NATIVE_PROGRAM): $(SOURCES) $(GEM_INPUTS) Makefile
	mkdir -p "$(@D)"
	$(TARGET_CC) $(CPPFLAGS) $(CFLAGS) $(WARNINGS) $(ABI_$(TARGET)) \
	    $(GEM_HEADERS) -fPIC -DPTTERM_NATIVE_GEM \
	    $(LDFLAGS) $(ELF_$(TARGET)) -nostdlib -no-pie \
	    -Wl,--hash-style=sysv,-z,now,-e,_start,-z,noexecstack,--dynamic-linker,$(INTERPRETER) \
	    -L"$(GEM_LIB)" -Wl,-rpath-link,"$(GEM_LIB)" \
	    -o "$@" "$(GEM_CRT)" $(SOURCES) -laes -lvdi -lc -lgcc $(LDLIBS)

$(GEM_CRT) $(GEM_LIB)/libaes.so $(GEM_LIB)/libvdi.so $(GEM_LIB)/libc.so:
	@echo "Missing $@. Set GEM_SDK to an installed pTOS GEM development prefix." >&2
	@exit 1

$(RESOURCE): resources/build-rsc.py
	mkdir -p "$(@D)"
	$(PYTHON) "$<" "$@"

$(HOST_PROGRAM): $(SOURCES) Makefile
	mkdir -p "$(@D)"
	$(HOST_CC) $(HOST_CFLAGS) $(WARNINGS) -o "$@" $(SOURCES)

check: $(NATIVE_PROGRAM)
	$(TARGET_CC) $(ABI_$(TARGET)) $(WARNINGS) $(GEM_HEADERS) -fsyntax-only tests/gem-headers.c
	$(TARGET_CC) $(ABI_$(TARGET)) $(WARNINGS) $(GEM_HEADERS) -DVDI_HEADER_FIRST \
	    -fsyntax-only tests/gem-headers.c
	sh tests/check-elf.sh "$(TARGET)" "$(TARGET_READELF)" "$(NATIVE_PROGRAM)" "$(INTERPRETER)"

test: $(HOST_PROGRAM)
	output=$$("$(HOST_PROGRAM)") && test "$$output" = 'pt/Term SDK build probe'

stage: $(STAGE)/PTTERM.TOS $(STAGE)/PTTERM.RSC $(STAGE)/LICENSE

$(STAGE)/PTTERM.TOS: $(NATIVE_PROGRAM)
	install -d "$(@D)"
	install -m 755 "$<" "$@"

$(STAGE)/PTTERM.RSC: $(RESOURCE)
	install -d "$(@D)"
	install -m 644 "$<" "$@"

$(STAGE)/LICENSE: LICENSE
	install -d "$(@D)"
	install -m 644 "$<" "$@"

clean:
	rm -rf build dist
