# The agent's sources, the same for both builds (Makefile: the Atmosphère
# sysmodule; switch2.mk: the kaiHEN plugin).
CFILES      := main.c agent_core.c agent_ipc.c agent_relay.c agent_access.c agent_home.c \
               pctl_ops.c pctl_dump.c pure.c fw_compat.c rescue.c write_guard.c time_ops.c calendar.c local_time.c sysinfo.c sys_platform.c \
               playstats.c playstats_logic.c playlog.c nacp.c nacp_read.c \
               console_info.c console_info_pure.c \
               bl_json.c mqtt_packet.c mqtt_client.c bl_kv.c bl_link_conf.c bl_console_id.c sync_conf.c sync_apply.c sync_records.c sync_exec.c agent_outbox.c outbox_platform.c \
               sync_ask.c sync_entities.c sync_discovery.c sync_state.c sync_system.c sync_watch.c sync_cards.c sync_engine.c \
               bl_address.c bl_net.c bl_tls.c bl_session.c sync_icons.c sync_titles.c sync_owners.c sync_notices.c sync_rules.c sync_group.c sync_common.c sync_time.c sync_group_activity.c sync_people.c sync_breaks.c sync_week.c sync_seen.c bl_jread.c bl_app.c bl_notices.c bl_relay.c bl_grants.c \
               bl_latest.c bl_http.c bl_ntp.c bl_agent_conf.c bl_log.c bl_redact.c bl_trace.c bl_awake.c bl_pulse.c \
               outbox.c sealed_box.c sealed_box_nx.c device_key.c bl_sign.c lantern_request.c lantern_pin.c monocypher.c monocypher-ed25519.c
