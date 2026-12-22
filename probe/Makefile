# The console probe (probe/README.md): a text-only homebrew that asks the console
# what PlayGuard needs and writes the answers to the SD card. Two builds of the
# same source:
#
#   make                   out/boreale-probe.nro          for the Switch (libnx, devkitPro)
#   make PLATFORM=switch2  out/boreale-probe-switch2.nro  for the Switch 2 (libounce, ounce-devkit)
#
# It links boreale-link's modules (../modules/playguard) and the kit's console
# helpers (boreale-kit's source/core), like the agent: the kit sits beside this
# library (KIT, or the commit agent/KIT_REF names when CI fetches it).
#
# PROBE_VERSION: the version alone (the NACP's, which holds 15 characters).
# PROBE_BUILD: the full build ("0.4.0-main+a1b2c3d"), on the screen, in the log
# and in the report; the version when it is not given.
ifeq ($(strip $(DEVKITPRO)),)
$(error "Please set DEVKITPRO in your environment. export DEVKITPRO=<path to>/devkitpro")
endif

PLATFORM      ?= switch
PROBE_VERSION ?= 0.0.0
PROBE_BUILD   ?= $(PROBE_VERSION)
KIT           ?= ../../boreale-kit/source
LINK          := ..
PG            := ../modules/playguard

TARGET   := boreale-probe
CFILES   := probe_main.c probe_ldn.c probe_link.c probe_text.c probe_menu.c probe_view.c probe_gfx.c probe_font.c bl_kv.c \
            pctl_ops.c pctl_dump.c pure.c fw_compat.c rescue.c time_ops.c \
            write_guard.c sysinfo.c sys_platform.c nacp.c nacp_read.c \
            bl_log.c bl_trace.c
VPATH    := source $(PG)/core $(KIT)/core $(LINK)/source
INCLUDES := -Isource -I$(KIT) -I$(KIT)/core -I$(PG) -I$(PG)/core -I$(LINK)/source

PREFIX := $(DEVKITPRO)/devkitA64/bin/aarch64-none-elf-
PORTLIB := $(DEVKITPRO)/portlibs/switch

ifeq ($(PLATFORM),switch2)
include $(DEVKITPRO)/libounce/switch2_cpu.mk
SDK      := $(DEVKITPRO)/libounce
ARCH     := $(SWITCH2_CPU) -mtp=soft -fPIE
DEFS     := -D__SWITCH__ -D__SWITCH2__ -I$(DEVKITPRO)/portlibs/switch2/include
LIBPATHS := -L$(DEVKITPRO)/portlibs/switch2/lib -L$(SDK)/lib -L$(PORTLIB)/lib
NRO      := out/$(TARGET)-switch2.nro
else ifeq ($(PLATFORM),switch)
SDK      := $(DEVKITPRO)/libnx
ARCH     := -march=armv8-a+crc+crypto -mtune=cortex-a57 -mtp=soft -fPIE
DEFS     := -D__SWITCH__
LIBPATHS := -L$(SDK)/lib -L$(PORTLIB)/lib
NRO      := out/$(TARGET).nro
else
$(error "PLATFORM is switch or switch2")
endif

BUILD   := build/$(PLATFORM)
OFILES  := $(addprefix $(BUILD)/,$(CFILES:.c=.o))
CFLAGS  := -g -Wall -Wextra -Werror -O2 -ffunction-sections -fdata-sections $(ARCH) -std=gnu11 $(DEFS) \
           -I$(SDK)/include -I$(PORTLIB)/include $(INCLUDES) -DPROBE_VERSION=\"$(PROBE_BUILD)\"
LDFLAGS := -specs=$(SDK)/switch.specs -g $(ARCH) -Wl,--gc-sections
LIBS    := -lz -lnx -lm

.PHONY: all clean
all: $(NRO)

$(BUILD)/%.o: %.c | $(BUILD)
	$(PREFIX)gcc -MMD -MP $(CFLAGS) -c $< -o $@

$(BUILD)/$(TARGET).elf: $(OFILES)
	$(PREFIX)gcc $(LDFLAGS) $(OFILES) $(LIBPATHS) $(LIBS) -o $@

# Both builds carry a NACP (name, author, version) and the icon, so the launcher
# shows a homebrew's usual facts. The Switch 2 loader reads the same NRO asset
# section (Olmectron's nx2-flow builds its menu this way).
TITLE := Boreale probe
ifeq ($(PLATFORM),switch2)
TITLE := Boreale probe (Switch 2)
endif

$(BUILD)/$(TARGET).nacp: Makefile | $(BUILD)
	$(DEVKITPRO)/tools/bin/nacptool --create "$(TITLE)" "JigSawFr" "$(PROBE_VERSION)" $@
$(NRO): $(BUILD)/$(TARGET).elf $(BUILD)/$(TARGET).nacp icon.jpg | out
	$(DEVKITPRO)/tools/bin/elf2nro $< $@ --nacp=$(BUILD)/$(TARGET).nacp --icon=icon.jpg

$(BUILD) out:
	mkdir -p $@

clean:
	rm -rf build out

-include $(OFILES:.o=.d)
