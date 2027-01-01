# boreale-link's host tests: `make test` builds and runs them with the
# sanitizers, the way CI does. The library itself is built by each homebrew
# from source/ (its own toolchain and flags).
CC      ?= cc
CFLAGS  ?= -std=gnu11 -Wall -Wextra -Wshadow -Werror -fsanitize=address,undefined -fno-omit-frame-pointer \
           -fno-sanitize-recover=undefined
OUT     := build/tests
INC     := -Isource -Itests -Imodules/playguard/sync -Iagent/source -Itests/stubs -Imodules/playguard/core -Imodules/playguard/util

codec_SRC   := source/bl_json.c source/bl_kv.c source/mqtt_packet.c tests/codec/test.c
session_SRC := source/bl_trace.c source/mqtt_packet.c source/mqtt_client.c source/bl_session.c tests/session/test.c
address_SRC := source/bl_address.c source/bl_trace.c source/bl_net.c tests/address/test.c
console_id_SRC := source/bl_console_id.c source/bl_kv.c source/bl_link_conf.c modules/playguard/sync/sync_conf.c tests/console_id/test.c
link_conf_SRC := source/bl_kv.c source/bl_link_conf.c tests/link_conf/test.c
app_SRC     := source/bl_kv.c source/bl_app.c tests/app/test.c
notices_SRC := source/bl_kv.c source/bl_json.c source/bl_jread.c source/bl_app.c source/bl_notices.c tests/notices/test.c
cache_SRC   := source/bl_kv.c source/bl_cache.c tests/cache/test.c
prefs_SRC   := source/bl_kv.c source/bl_prefs.c tests/prefs/test.c
updates_SRC := source/bl_kv.c source/bl_app.c source/bl_updates.c tests/updates/test.c
relay_SRC   := source/bl_app.c source/bl_kv.c source/bl_relay.c source/bl_relay_nx.c tests/relay/test.c
latest_SRC  := source/bl_kv.c source/bl_link_conf.c source/bl_latest.c tests/latest/test.c
http_SRC    := source/bl_trace.c source/bl_address.c source/bl_net.c source/bl_http.c tests/http/test.c
ntp_SRC     := source/bl_trace.c source/bl_ntp.c source/bl_address.c source/bl_net.c tests/ntp/test.c
agent_conf_SRC := source/bl_kv.c source/bl_log.c source/bl_agent_conf.c tests/agent_conf/test.c
redact_SRC  := source/bl_redact.c tests/redact/test.c
log_SRC     := source/bl_log.c source/bl_trace.c tests/log/test.c
rules_SRC   := source/bl_kv.c source/bl_jread.c modules/playguard/sync/sync_rules.c modules/playguard/sync/sync_breaks.c modules/playguard/sync/sync_week.c tests/rules/test.c
breaks_SRC  := modules/playguard/sync/sync_breaks.c tests/breaks/test.c
hosver_SRC  := source/bl_hosver.c tests/hosver/test.c
awake_SRC   := source/bl_awake.c tests/awake/test.c
pulse_SRC   := source/bl_pulse.c tests/pulse/test.c
screen_SRC  := source/bl_kv.c source/bl_trace.c modules/playguard/sync/sync_exec.c modules/playguard/sync/sync_records.c modules/playguard/sync/sync_conf.c modules/playguard/sync/sync_apply.c source/bl_link_conf.c source/bl_jread.c tests/screen/test.c
screen_INC  := -Imodules/playguard -include stdbool.h -include stddef.h
week_SRC    := source/bl_kv.c modules/playguard/sync/sync_week.c tests/week/test.c
owners_SRC  := source/bl_jread.c modules/playguard/sync/sync_owners.c modules/playguard/util/playlog.c tests/owners/test.c
apply_SRC   := modules/playguard/sync/sync_apply.c modules/playguard/sync/sync_conf.c source/bl_kv.c source/bl_link_conf.c source/bl_jread.c tests/apply/test.c
orders_SRC  := modules/playguard/sync/sync_apply.c modules/playguard/sync/sync_conf.c source/bl_kv.c source/bl_link_conf.c source/bl_jread.c tests/orders/test.c
engine_SRC  := source/bl_trace.c source/bl_address.c source/bl_net.c source/mqtt_packet.c source/mqtt_client.c source/bl_session.c source/bl_kv.c source/bl_link_conf.c source/bl_json.c source/bl_jread.c modules/playguard/sync/sync_conf.c modules/playguard/sync/sync_apply.c modules/playguard/sync/sync_records.c modules/playguard/sync/sync_engine.c modules/playguard/sync/sync_group.c modules/playguard/sync/sync_time.c modules/playguard/sync/sync_ask.c tests/engine/test.c
cards_SRC   := source/bl_kv.c modules/playguard/sync/sync_cards.c tests/cards/test.c
ask_SRC     := source/bl_trace.c source/bl_kv.c source/bl_json.c source/bl_jread.c source/bl_link_conf.c modules/playguard/sync/sync_conf.c modules/playguard/sync/sync_ask.c tests/ask/test.c
seen_SRC    := source/bl_kv.c modules/playguard/sync/sync_seen.c tests/seen/test.c
agent_SRC    := modules/playguard/sync/sync_apply.c agent/source/agent_core.c agent/source/agent_relay.c agent/source/agent_access.c source/bl_relay.c source/bl_grants.c source/bl_jread.c source/bl_json.c source/bl_app.c source/bl_kv.c source/bl_log.c source/bl_trace.c modules/playguard/sync/sync_conf.c modules/playguard/sync/sync_records.c tests/agent/test.c
system_SRC  := source/bl_json.c source/bl_jread.c source/bl_kv.c source/bl_link_conf.c source/bl_latest.c modules/playguard/core/console_info_pure.c modules/playguard/sync/sync_conf.c modules/playguard/sync/sync_system.c modules/playguard/sync/sync_discovery.c modules/playguard/sync/sync_entities.c tests/system/test.c
compat_SRC  := modules/playguard/core/fw_compat.c tests/compat/test.c
rescue_SRC  := modules/playguard/core/rescue.c tests/rescue/test.c
group_SRC   := source/bl_json.c source/bl_jread.c modules/playguard/sync/sync_group.c modules/playguard/sync/sync_time.c tests/group/test.c
group_activity_SRC := source/bl_trace.c source/bl_json.c source/bl_jread.c source/bl_kv.c modules/playguard/sync/sync_week.c modules/playguard/sync/sync_group.c modules/playguard/sync/sync_time.c modules/playguard/sync/sync_group_activity.c tests/group_activity/test.c
common_SRC  := source/bl_kv.c source/bl_json.c source/bl_jread.c modules/playguard/sync/sync_group.c modules/playguard/sync/sync_time.c modules/playguard/sync/sync_common.c tests/common/test.c
time_SRC    := source/bl_json.c source/bl_jread.c modules/playguard/sync/sync_time.c tests/time/test.c
lantern_SRC := source/bl_trace.c source/bl_address.c source/bl_net.c source/bl_http.c source/bl_sign.c modules/lantern/lantern_request.c third_party/monocypher/monocypher.c third_party/monocypher/monocypher-ed25519.c tests/lantern/test.c
lantern_INC := -Imodules/lantern
tls_SRC     := source/bl_trace.c tests/tls/test.c
# A real TLS server against lantern_pin: needs libmbedtls-dev.
pin_SRC     := source/bl_trace.c source/bl_address.c source/bl_net.c modules/lantern/lantern_pin.c tests/pin/test.c
pin_INC     := -Imodules/lantern
pin_LIBS    := -lmbedtls -lmbedx509 -lmbedcrypto
home_SRC    := agent/source/agent_home.c tests/home/test.c
tls_INC     := -Itests/tls
people_SRC  := source/bl_json.c source/bl_jread.c modules/playguard/sync/sync_group.c modules/playguard/sync/sync_time.c modules/playguard/sync/sync_people.c tests/people/test.c
TESTS       := address screen hosver console_id compat rescue awake pulse agent codec session link_conf app notices cache prefs updates relay latest http ntp agent_conf log redact rules breaks apply week owners seen orders engine system group common time group_activity people cards lantern pin tls ask home

.PHONY: test clean client-check
# The folder another author copies (client/export.sh) compiles on its own.
client-check: FORCE
	@rm -rf build/client && client/export.sh build/client
	@cd build/client && for f in *.c; do $(CC) $(filter-out -fsanitize% -fno-%,$(CFLAGS)) -I. -c $$f -o /dev/null; done

test: client-check $(addprefix $(OUT)/,$(TESTS))
	@set -e; for t in $(filter-out client-check,$^); do $$t; done

$(OUT)/%: FORCE
	@mkdir -p $(OUT)
	$(CC) $(CFLAGS) $(INC) $($*_INC) $($*_SRC) -o $@ $($*_LIBS) -lm

FORCE:

clean:
	rm -rf build
