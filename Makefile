# Amino Makefile
# nano-style Shell text editor for AmigaOS, built with the Bartman/Abyss ELF toolchain
# (m68k-amiga-elf-gcc, VS Code "amiga-debug" extension), ELF + elf2hunk.
#
# Override paths from the command line if needed, e.g.:
#   make BARTMAN=/path/to/bartman/bin/linux

BARTMAN ?= $(lastword $(sort $(wildcard $(HOME)/.vscode/extensions/bartmanabyss.amiga-debug-*/bin/linux)))

program = out/Amino

CC       := $(BARTMAN)/opt/bin/m68k-amiga-elf-gcc
AS       := $(BARTMAN)/opt/bin/m68k-amiga-elf-as
OBJDUMP  := $(BARTMAN)/opt/bin/m68k-amiga-elf-objdump
ELF2HUNK := $(BARTMAN)/elf2hunk
SDKDIR   := $(BARTMAN)/opt/m68k-amiga-elf/sys-include

CCFLAGS = -g -MP -MMD -m68000 -O2 -nostdlib \
          -Wextra -Wno-unused-function -Wno-volatile-register-var \
          -DNO_INLINE_STDARG \
          -fomit-frame-pointer -fno-tree-loop-distribute-patterns -fno-builtin \
          -fno-exceptions -ffunction-sections -fdata-sections \
          -Isrc -I$(SDKDIR)

ASFLAGS = -mcpu=68000 -g --register-prefix-optional -I$(SDKDIR)
LDFLAGS = -Wl,--emit-relocs,--gc-sections,-Ttext=0,-Map=$(program).map

$(shell mkdir -p obj out)

src_c   := $(wildcard src/*.c)
src_obj := $(addprefix obj/,$(patsubst src/%.c,%.o,$(src_c)))
support_obj := obj/gcc8_c_support.o obj/gcc8_a_support.o
objects := $(src_obj) $(support_obj)

# Kickstart ROM for the fs-uae test boots; override with make KICKSTART=...
KICKSTART ?= $(HOME)/amiga/roms/kick31.rom

.PHONY: all clean test-boot host test

all: $(program)

# Full-OS integration test: boots the frozen WB3.1+SetPatch baseline
# (baseline/, one-time snapshot - see README.md) as DH0 under fs-uae, with
# this project directory mounted as a second volume (Amino:) so the
# freshly built out/Amino is visible with no deploy step. Distinct from
# the F5 debug launch (.vscode/launch.json), which boots the bare
# Kickstart ROM and skips Workbench/SetPatch entirely.
test-boot: $(program)
	fs-uae test/wb31-boot.fs-uae --kickstart_file="$(KICKSTART)" \
		--hard_drive_0="$(CURDIR)/baseline" --hard_drive_1="$(CURDIR)"

$(program): $(program).elf
	$(info Elf2Hunk $@)
	@$(ELF2HUNK) $(program).elf $(program)
	@cp $(program) $(program).exe

$(program).elf: $(objects)
	$(info Linking $@)
	@$(CC) $(CCFLAGS) $(LDFLAGS) $(objects) -o $@
	@$(OBJDUMP) --disassemble --no-show-raw-ins \
	    --visualize-jumps -S $@ >$(program).s

# Host build of the same editor core (POSIX terminal instead of the Amiga
# console), used by the automated tests in test/.
host_src := src/term.c src/buf.c src/screen.c src/edit.c host/sys_posix.c

host: out/amino-host

out/amino-host: $(host_src) src/amino.h
	$(info Building host binary $@)
	@cc -DAMINO_HOST -O1 -g -Wall -Wextra -Isrc $(host_src) -o $@

test: out/amino-host
	python3 test/run_tests.py

# The archive, from what is already built (does not compile anything).
LHA ?= out/Amino.lha
lha:
	@python3 support/make_lha.py $(LHA) Amino/Amino:$(program) Amino/README.md:README.md

# Both files for Aminet. The version comes from the source.
aminet: all
	@mkdir -p out/aminet
	@$(MAKE) --no-print-directory lha LHA=out/aminet/Amino.lha
	@v=$$(sed -n 's/^#define AMINO_VERSION *"\(.*\)".*/\1/p' src/amino.h); \
	  test -n "$$v" && sed "s/@VERSION@/$$v/" support/aminet/Amino.readme >out/aminet/Amino.readme

.PHONY: lha aminet

clean:
	$(info Cleaning...)
	@find obj out -mindepth 1 -maxdepth 1 -type f -delete 2>/dev/null || true

-include $(src_obj:.o=.d)
-include obj/gcc8_c_support.d obj/gcc8_a_support.d

$(src_obj) : obj/%.o : src/%.c
	$(info Compiling $<)
	@$(CC) $(CCFLAGS) -c -o $@ $<

obj/gcc8_c_support.o : support/gcc8_c_support.c
	$(info Compiling $<)
	@$(CC) $(CCFLAGS) -c -o $@ $<

obj/gcc8_a_support.o : support/gcc8_a_support.s
	$(info Assembling $<)
	@$(AS) $(ASFLAGS) --MD obj/gcc8_a_support.d -o $@ $<
