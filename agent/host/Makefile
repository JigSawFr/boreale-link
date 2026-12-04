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

INC     := -I$(TOPDIR)/shim -I$(LINK)/agent/source -I$(LINK)/source -I$(PG) -I$(PG)/core -I$(PG)/sync -I$(PG)/util -I$(KIT) -I$(KIT)/core
CFLAGS  ?= -std=gnu11 -O1 -g -Wall -Wextra -Wno-deprecated-declarations -Wno-unused-parameter
CFLAGS  += -DNX_HOST_TEST -DAGENT_VERSION=\"$(AGENT_VERSION)\" -DAGENT_BUILD=\"$(AGENT_BUILD)\" $(INC)

# Everything the console build compiles (agent/Makefile's CFILES) except what
# talks to a service: those have a fake in fake_console.c / host_ipc.c.
REAL := $(LINK)/agent/source/agent_core.c $(LINK)/agent/source/agent_relay.c \
        $(PG)/core/pure.c $(PG)/core/console_info_pure.c \
        $(KIT)/core/calendar.c $(KIT)/core/write_guard.c $(KIT)/core/nacp.c \
        $(wildcard $(PG)/sync/*.c) $(PG)/util/playlog.c \
        $(addprefix $(LINK)/source/,bl_json.c mqtt_packet.c mqtt_client.c bl_kv.c bl_link_conf.c bl_net.c bl_tls.c bl_session.c \
          bl_jread.c bl_app.c bl_notices.c bl_relay.c bl_latest.c bl_http.c bl_ntp.c bl_agent_conf.c bl_log.c bl_trace.c bl_cache.c bl_awake.c)
SRC  := $(REAL) $(LINK)/agent/source/main.c $(TOPDIR)/fake_console.c $(TOPDIR)/host_ipc.c $(TOPDIR)/host_main.c
OBJ  := $(patsubst %.c,$(OUT)/%.o,$(subst /,_,$(subst $(LINK)/,,$(subst $(KIT)/,kit_,$(SRC)))))

.PHONY: all clean
all: $(OUT)/boreale-link-host
$(OUT)/boreale-link-host: $(SRC)
	@mkdir -p $(OUT)
	$(CC) $(CFLAGS) $(SRC) -Dmain=agent_main -o $@ -lpthread -lz -lm
clean:
	rm -rf $(OUT)
