# boreale-link's host tests: `make test` builds and runs them with the
# sanitizers, the way CI does. The library itself is built by each homebrew
# from source/ (its own toolchain and flags).
CC      ?= cc
CFLAGS  ?= -std=gnu11 -Wall -Wextra -Wshadow -Werror -fsanitize=address,undefined -fno-omit-frame-pointer \
           -fno-sanitize-recover=undefined
OUT     := build/tests
INC     := -Isource -Itests -Imodules/playguard/sync -Iagent/source -Itests/stubs

codec_SRC   := source/bl_json.c source/bl_kv.c source/mqtt_packet.c tests/codec/test.c
session_SRC := source/bl_trace.c source/mqtt_packet.c source/mqtt_client.c source/bl_session.c tests/session/test.c
link_conf_SRC := source/bl_kv.c source/bl_link_conf.c tests/link_conf/test.c
app_SRC     := source/bl_kv.c source/bl_app.c tests/app/test.c
notices_SRC := source/bl_kv.c source/bl_json.c source/bl_jread.c source/bl_app.c source/bl_notices.c tests/notices/test.c
cache_SRC   := source/bl_kv.c source/bl_cache.c tests/cache/test.c
prefs_SRC   := source/bl_kv.c source/bl_prefs.c tests/prefs/test.c
updates_SRC := source/bl_kv.c source/bl_app.c source/bl_updates.c tests/updates/test.c
relay_SRC   := source/bl_app.c source/bl_kv.c source/bl_relay.c source/bl_relay_nx.c tests/relay/test.c
latest_SRC  := source/bl_kv.c source/bl_link_conf.c source/bl_latest.c tests/latest/test.c
http_SRC    := source/bl_trace.c source/bl_net.c source/bl_http.c tests/http/test.c
ntp_SRC     := source/bl_trace.c source/bl_ntp.c source/bl_net.c tests/ntp/test.c
agent_conf_SRC := source/bl_kv.c source/bl_log.c source/bl_agent_conf.c tests/agent_conf/test.c
log_SRC     := source/bl_log.c source/bl_trace.c tests/log/test.c
rules_SRC   := source/bl_kv.c source/bl_jread.c modules/playguard/sync/sync_rules.c modules/playguard/sync/sync_breaks.c modules/playguard/sync/sync_week.c tests/rules/test.c
breaks_SRC  := modules/playguard/sync/sync_breaks.c tests/breaks/test.c
awake_SRC   := source/bl_awake.c tests/awake/test.c
week_SRC    := source/bl_kv.c modules/playguard/sync/sync_week.c tests/week/test.c
apply_SRC   := modules/playguard/sync/sync_apply.c modules/playguard/sync/sync_conf.c source/bl_kv.c source/bl_link_conf.c source/bl_jread.c tests/apply/test.c
orders_SRC  := modules/playguard/sync/sync_apply.c modules/playguard/sync/sync_conf.c source/bl_kv.c source/bl_link_conf.c source/bl_jread.c tests/orders/test.c
engine_SRC  := source/bl_trace.c source/bl_net.c source/mqtt_packet.c source/mqtt_client.c source/bl_session.c source/bl_kv.c source/bl_link_conf.c source/bl_json.c source/bl_jread.c modules/playguard/sync/sync_conf.c modules/playguard/sync/sync_apply.c modules/playguard/sync/sync_records.c modules/playguard/sync/sync_engine.c tests/engine/test.c
seen_SRC    := source/bl_kv.c modules/playguard/sync/sync_seen.c tests/seen/test.c
agent_SRC    := agent/source/agent_core.c agent/source/agent_relay.c source/bl_relay.c source/bl_app.c source/bl_kv.c source/bl_log.c source/bl_trace.c modules/playguard/sync/sync_conf.c modules/playguard/sync/sync_records.c tests/agent/test.c
TESTS       := awake agent codec session link_conf app notices cache prefs updates relay latest http ntp agent_conf log rules breaks apply week seen orders engine

.PHONY: test clean
test: $(addprefix $(OUT)/,$(TESTS))
	@set -e; for t in $^; do $$t; done

$(OUT)/%: FORCE
	@mkdir -p $(OUT)
	$(CC) $(CFLAGS) $(INC) $($*_SRC) -o $@

FORCE:

clean:
	rm -rf build
