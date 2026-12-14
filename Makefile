.DEFAULT_GOAL := all
.DELETE_ON_ERROR:

TARGET ?= x32
HOST_CC ?= cc

TRIPLE_m68k := m68k-unknown-ptos-prgelf
TRIPLE_arm := arm-unknown-ptos-elf
TRIPLE_x32 := x86_64-unknown-ptos-elfx32

ABI_m68k := -m68020-60
ABI_arm := -march=armv7-a -marm -mfpu=vfpv3-d16 -mfloat-abi=hard
ABI_x32 := -mx32

ifeq ($(TRIPLE_$(TARGET)),)
$(error Unknown TARGET '$(TARGET)'. Choose m68k, arm or x32)
endif

CROSS_COMPILE ?= $(TRIPLE_$(TARGET))-
TARGET_CC := $(CROSS_COMPILE)gcc
TARGET_READELF := $(CROSS_COMPILE)readelf
WARNINGS := -std=c11 -Wall -Wextra -Wpedantic -Werror

SOURCES := src/main.c
NATIVE_START := src/start.S
NATIVE_PROGRAM := build/$(TARGET)/PTTERM.TOS
HOST_PROGRAM := build/host/pt-term
STAGE := dist/$(TARGET)

.PHONY: all check test stage clean
all: $(NATIVE_PROGRAM)

$(NATIVE_PROGRAM): $(NATIVE_START) $(SOURCES) Makefile
	mkdir -p "$(@D)"
	$(TARGET_CC) $(CPPFLAGS) $(CFLAGS) $(WARNINGS) $(ABI_$(TARGET)) \
	    $(LDFLAGS) -nostartfiles -static -no-pie -Wl,--emit-relocs,-e,_start,-z,noexecstack \
	    -o "$@" $(NATIVE_START) $(SOURCES) $(LDLIBS)

$(HOST_PROGRAM): $(SOURCES) Makefile
	mkdir -p "$(@D)"
	$(HOST_CC) $(HOST_CFLAGS) $(WARNINGS) -o "$@" $(SOURCES)

check: $(NATIVE_PROGRAM)
	sh tests/check-elf.sh "$(TARGET)" "$(TARGET_READELF)" "$(NATIVE_PROGRAM)"

test: $(HOST_PROGRAM)
	output=$$("$(HOST_PROGRAM)") && test "$$output" = 'pt/Term SDK build probe'

stage: $(STAGE)/PTTERM.TOS $(STAGE)/LICENSE

$(STAGE)/PTTERM.TOS: $(NATIVE_PROGRAM)
	install -d "$(@D)"
	install -m 755 "$<" "$@"

$(STAGE)/LICENSE: LICENSE
	install -d "$(@D)"
	install -m 644 "$<" "$@"

clean:
	rm -rf build dist
