# The agent on a desktop: agent/source/main.c, unchanged, linked against a
# fake console (fake_console.c) and a control channel in place of the IPC
# services (host_ipc.c). See README.md. Needs boreale-kit beside this
# repository for its headers and pure code (the agent's own build does too).
#   make -C agent/host            -> out/boreale-link-host
TOPDIR  ?= $(CURDIR)
LINK    := $(TOPDIR)/../..
KIT     ?= $(LINK)/../boreale-kit/source
PG      := $(LINK)/modules/playguard
OUT     := $(TOPDIR)/out
CC      ?= cc
AGENT_VERSION ?= 0.0.0-host
AGENT_BUILD   ?= $(shell git -C $(LINK) rev-parse --short=9 HEAD 2>/dev/null)
AGENT_SOURCE  ?= boreale-link
AGENT_CHANNEL ?= commit

INC     := -I$(TOPDIR)/shim -I$(LINK)/agent/source -I$(LINK)/source -I$(PG) -I$(PG)/core -I$(PG)/sync -I$(PG)/util -I$(KIT) -I$(KIT)/core -I$(LINK)/modules/lantern
CFLAGS  ?= -std=gnu11 -O1 -g -Wall -Wextra -Wno-deprecated-declarations -Wno-unused-parameter
CFLAGS  += -DNX_HOST_TEST -DAGENT_VERSION=\"$(AGENT_VERSION)\" -DAGENT_BUILD=\"$(AGENT_BUILD)\" \
           -DAGENT_SOURCE=\"$(AGENT_SOURCE)\" -DAGENT_CHANNEL=\"$(AGENT_CHANNEL)\" $(INC)
# The common time's waits (sync_common.h), short enough for a test to see a
# console lost and found again: two minutes and fifteen seconds on a console.
COMMON_GRACE_MS  ?= 8000
COMMON_SETTLE_MS ?= 2000
# The waiting backups are looked at twice a second here, not every ten.
CHECKS_TICK_MS   ?= 500
CFLAGS  += -DCHECKS_TICK_MS=$(CHECKS_TICK_MS)
CFLAGS  += -DSYNC_COMMON_GRACE_MS=$(COMMON_GRACE_MS)ULL -DSYNC_COMMON_SETTLE_MS=$(COMMON_SETTLE_MS)ULL

# Everything the console build compiles (agent/Makefile's CFILES) except what
# talks to a service: those have a fake in fake_console.c / host_ipc.c.
REAL := $(LINK)/agent/source/agent_core.c $(LINK)/agent/source/agent_home.c $(LINK)/agent/source/agent_relay.c $(LINK)/agent/source/agent_access.c $(LINK)/agent/source/agent_outbox.c \
        $(KIT)/core/outbox.c $(KIT)/core/sealed_box.c $(LINK)/modules/lantern/lantern_request.c $(LINK)/modules/lantern/lantern_pin.c \
        $(LINK)/third_party/monocypher/monocypher.c $(LINK)/third_party/monocypher/monocypher-ed25519.c \
        $(PG)/core/pure.c $(PG)/core/fw_compat.c $(PG)/core/console_info_pure.c $(KIT)/core/sys_platform.c \
        $(KIT)/core/calendar.c $(KIT)/core/write_guard.c $(KIT)/core/nacp.c \
        $(wildcard $(PG)/sync/*.c) $(PG)/util/playlog.c \
        $(addprefix $(LINK)/source/,bl_json.c mqtt_packet.c mqtt_client.c bl_kv.c bl_link_conf.c bl_console_id.c bl_address.c bl_net.c bl_tls.c bl_session.c \
          bl_jread.c bl_app.c bl_notices.c bl_relay.c bl_grants.c bl_latest.c bl_http.c bl_ntp.c bl_agent_conf.c bl_log.c bl_redact.c bl_trace.c bl_cache.c bl_awake.c bl_pulse.c bl_sign.c)
SRC  := $(REAL) $(LINK)/agent/source/main.c $(TOPDIR)/fake_console.c $(TOPDIR)/fake_outbox.c $(TOPDIR)/host_ipc.c $(TOPDIR)/host_main.c
OBJ  := $(patsubst %.c,$(OUT)/%.o,$(subst /,_,$(subst $(LINK)/,,$(subst $(KIT)/,kit_,$(SRC)))))

.PHONY: all clean
all: $(OUT)/boreale-link-host
$(OUT)/boreale-link-host: $(SRC)
	@mkdir -p $(OUT)
	$(CC) $(CFLAGS) $(SRC) -Dmain=agent_main -o $@ -lpthread -lmbedtls -lmbedx509 -lmbedcrypto -lz -lm
clean:
	rm -rf $(OUT)
