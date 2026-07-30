# Makefile — greenlight_rt
#
# The real-time controller. Plain C11 and POSIX threads, no dependencies beyond
# a libc: nothing to install, and nothing whose timing behaviour is somebody
# else's business.
#
# Targets:
#   make          -> build ./build/greenlight_rt
#   make run      -> run the demo scenario through ../scripts/run_demo.sh
#   make clean    -> remove build/
#
# On measurements:
#   - The measurement target is Linux with SCHED_FIFO, which needs either sudo
#     or `setcap cap_sys_nice+ep build/greenlight_rt`.
#   - macOS builds and runs for DEVELOPMENT, through the shim in rt_task.c.
#     Timing numbers taken there mean nothing: no real-time policy, no CPU
#     affinity.

CC      ?= cc
CSTD     = -std=c11
WARN     = -Wall -Wextra -Wpedantic -Wshadow -Wstrict-prototypes
OPT      = -O2 -g
DEFS     = -D_POSIX_C_SOURCE=200809L -D_GNU_SOURCE
INCLUDE  = -Iinclude -I../common
CFLAGS   = $(CSTD) $(WARN) $(OPT) $(DEFS) $(INCLUDE)
LDFLAGS  =

# librt only exists on Linux (clock_*); pthread alone is enough on macOS
UNAME_S := $(shell uname -s)
ifeq ($(UNAME_S),Linux)
LDLIBS   = -lpthread -lrt
else
LDLIBS   = -lpthread
endif

SRC_DIR  = src
BLD_DIR  = build

SOURCES  = $(wildcard $(SRC_DIR)/*.c)
OBJECTS  = $(patsubst $(SRC_DIR)/%.c,$(BLD_DIR)/%.o,$(SOURCES))
TARGET   = $(BLD_DIR)/greenlight_rt

.PHONY: all clean run

all: $(TARGET)

$(TARGET): $(OBJECTS) | $(BLD_DIR)
	$(CC) $(LDFLAGS) -o $@ $(OBJECTS) $(LDLIBS)

$(BLD_DIR)/%.o: $(SRC_DIR)/%.c | $(BLD_DIR)
	$(CC) $(CFLAGS) -c -o $@ $<

$(BLD_DIR):
	mkdir -p $(BLD_DIR)

run: $(TARGET)
	CONTROLLER_BIN="$(abspath $(TARGET))" ../scripts/run_demo.sh test1_4

clean:
	rm -rf $(BLD_DIR)
