# Makefile — strumenti di supporto (dashboard RT).
#
# Programmi indipendenti dal controllore (non linkati a controller/src):
# condividono solo il layout della shared memory (../common/telemetry_shm.h).
#
# Target:
#   make          -> build di ./build/dashboard
#   make clean    -> rimuove build/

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
