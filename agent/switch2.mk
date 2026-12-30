# The agent as a kaiHEN plugin (Switch 2, source/host_kaihen.c), built with the
# ounce-devkit and boreale-kit beside this library:
#
#   make -f switch2.mk AGENT_VERSION=1.2.0
#
# out/switch2/kaihen/plugins/boreale-link/ is what goes on the SD card: the
# .nso, toolbox.json and flags/manual.flag. It never starts with kaiHEN:
# manual.flag says so to kaiHEN 1.0.0, which starts every other plugin at boot.
# "auto_start": false in toolbox.json stays for a card still on an older one
# (1.0.0 ignores it): those waited without limit for a plugin they started, so
# one that died first held the boot.
#
# Cards on the screen (agent.conf's notify): built in when sw2-notify-lib is
# beside this library at the commit in NOTIFY_REF (needs libkaihen 1.0.0):
#
#   git clone https://github.com/ItsNerisma/sw2-notify-lib ../../sw2-notify-lib
#
# Without it, the agent builds the same and shows nothing.
ifeq ($(strip $(DEVKITPRO)),)
$(error "Please set DEVKITPRO in your environment. export DEVKITPRO=<path to>/devkitpro")
endif

TOPDIR ?= $(CURDIR)
include $(DEVKITPRO)/libounce/switch2_cpu.mk
SDK     := $(DEVKITPRO)/libounce
PORTLIB := $(DEVKITPRO)/portlibs/switch2
PREFIX  := $(DEVKITPRO)/devkitA64/bin/aarch64-none-elf-

PG      := ../modules/playguard
KIT     := ../../boreale-kit/source
BUILD   := build/switch2
PLUGIN  := out/switch2/kaihen/plugins/boreale-link
NSO     := $(PLUGIN)/boreale-link.nso

include files.mk
CFILES  += host_kaihen.c
VPATH   := source $(PG)/core $(PG)/sync $(PG)/util $(KIT)/core ../source ../modules/lantern ../third_party/monocypher

AGENT_VERSION ?= 0.0.0
AGENT_BUILD ?= $(shell git -C .. rev-parse --short=9 HEAD 2>/dev/null)
AGENT_SOURCE ?=
AGENT_CHANNEL ?=

ARCH    := $(SWITCH2_CPU) -mtp=soft -fPIE
CFLAGS  := -g -Wall -Wextra -Werror -O2 -ffunction-sections -fdata-sections $(ARCH) -std=gnu11 -D__SWITCH__ -D__SWITCH2__ \
           -I$(SDK)/include -I$(PORTLIB)/include -I$(DEVKITPRO)/portlibs/switch/include \
           -Isource -I$(KIT) -I$(KIT)/core -I$(PG) -I$(PG)/core -I$(PG)/sync -I../source -I../modules/lantern \
           -DAGENT_VERSION=\"$(AGENT_VERSION)\" -DAGENT_BUILD=\"$(AGENT_BUILD)\" \
           -DAGENT_SOURCE=\"$(AGENT_SOURCE)\" -DAGENT_CHANNEL=\"$(AGENT_CHANNEL)\"
# libounce_core, not libnx: no mimalloc, whose fixed costs do not fit a plugin's heap.
LDFLAGS := -specs=$(SDK)/switch.specs -g $(ARCH) -Wl,--gc-sections -L$(PORTLIB)/lib -L$(SDK)/lib \
           -L$(DEVKITPRO)/portlibs/switch/lib
LIBS    := -lkaihen_plugin -lz -lounce_core -lm
# Before OFILES: the cards add a source.
NOTIFY  ?= ../../sw2-notify-lib
.DEFAULT_GOAL := all
ifneq ($(wildcard $(NOTIFY)/notify.mk),)
SW2NOTIFY := $(NOTIFY)
include $(NOTIFY)/notify.mk
CFILES  += agent_cards.c
CFLAGS  += -DAGENT_CARDS $(SW2NOTIFY_CFLAGS)
LIBS    := $(SW2NOTIFY_LIB) $(LIBS) -lm
CARDS_NOTICES := $(PLUGIN)/sw2-notify-lib-LICENSES.md
endif
OFILES  := $(addprefix $(BUILD)/,$(CFILES:.c=.o))

.PHONY: all clean
all: $(NSO) $(PLUGIN)/toolbox.json $(PLUGIN)/flags/manual.flag $(CARDS_NOTICES)

$(BUILD)/%.o: %.c | $(BUILD)
	$(PREFIX)gcc -MMD -MP $(CFLAGS) -c $< -o $@

$(BUILD)/boreale-link.elf: $(OFILES) $(SW2NOTIFY_LIB)
	$(PREFIX)gcc $(LDFLAGS) $(OFILES) $(LIBS) -o $@

$(NSO): $(BUILD)/boreale-link.elf | $(PLUGIN)
	$(DEVKITPRO)/tools/bin/elf2nso $< $@

$(PLUGIN)/toolbox.json: toolbox-switch2.json | $(PLUGIN)
	cp $< $@

$(PLUGIN)/flags/manual.flag:
	mkdir -p $(dir $@) && : > $@

# The notices that go with a binary that holds the library.
$(PLUGIN)/sw2-notify-lib-LICENSES.md: $(NOTIFY)/LICENSE $(NOTIFY)/THIRD_PARTY_LICENSES.md | $(PLUGIN)
	cat $^ > $@

$(BUILD) $(PLUGIN):
	mkdir -p $@

clean:
	rm -rf $(BUILD) out/switch2

-include $(OFILES:.o=.d)
