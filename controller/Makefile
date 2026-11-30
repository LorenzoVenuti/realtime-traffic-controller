# Makefile — greenlight_rt
#
# Controller real-time del progetto Green_Light. C11 puro, pthread POSIX.
#
# Target:
#   make          -> build di ./build/greenlight_rt
#   make run      -> demo Test_1 (sumo-gui) via ../scripts/run_demo.sh
#   make clean    -> rimuove build/
#
# Note RT:
#   - Target di misura: Linux con SCHED_FIFO (serve sudo o
#     `setcap cap_sys_nice+ep build/greenlight_rt`).
#   - Su macOS il progetto compila e gira per SVILUPPO (shim in rt_task.c);
#     le misure per la relazione si fanno solo su Linux.

CC      ?= cc
CSTD     = -std=c11
WARN     = -Wall -Wextra -Wpedantic -Wshadow -Wstrict-prototypes
OPT      = -O2 -g
DEFS     = -D_POSIX_C_SOURCE=200809L -D_GNU_SOURCE
INCLUDE  = -Iinclude -I../common
CFLAGS   = $(CSTD) $(WARN) $(OPT) $(DEFS) $(INCLUDE) -MMD -MP
LDFLAGS  =

# librt esiste solo su Linux (clock_*); su macOS basta pthread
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

.DEFAULT_GOAL := all
-include $(OBJECTS:.o=.d)

.PHONY: all clean run test

all: $(TARGET)

$(TARGET): $(OBJECTS) | $(BLD_DIR)
	$(CC) $(LDFLAGS) -o $@ $(OBJECTS) $(LDLIBS)

$(BLD_DIR)/%.o: $(SRC_DIR)/%.c Makefile | $(BLD_DIR)
	$(CC) $(CFLAGS) -c -o $@ $<

$(BLD_DIR):
	mkdir -p $(BLD_DIR)

run: $(TARGET)
	CONTROLLER_BIN="$(abspath $(TARGET))" ../scripts/run_demo.sh test1_4

clean:
	rm -rf $(BLD_DIR)

test:
	python3 -m unittest discover -s ../tests -v
