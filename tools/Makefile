# Makefile — support tools (real-time dashboard).
#
# Built independently of the controller: nothing here links against
# controller/src. The only thing the two share is the shared memory layout in
# ../common/telemetry_shm.h, which is also the only thing they are allowed to
# share — the dashboard must never be able to affect the controller's timing.
#
# Targets:
#   make          -> ./build/dashboard
#   make clean    -> remove build/

CC      ?= cc
CSTD     = -std=c11
WARN     = -Wall -Wextra -Wpedantic -Wshadow -Wstrict-prototypes
OPT      = -O2 -g
DEFS     = -D_POSIX_C_SOURCE=200809L -D_GNU_SOURCE
INCLUDE  = -I../common
CFLAGS   = $(CSTD) $(WARN) $(OPT) $(DEFS) $(INCLUDE)
LDLIBS   = -lpthread

SRC_DIR  = src
BLD_DIR  = build

.PHONY: all clean

all: $(BLD_DIR)/dashboard

$(BLD_DIR)/dashboard: $(SRC_DIR)/dashboard.c | $(BLD_DIR)
	$(CC) $(CFLAGS) -o $@ $< $(LDLIBS)

$(BLD_DIR):
	mkdir -p $(BLD_DIR)

clean:
	rm -rf $(BLD_DIR)
