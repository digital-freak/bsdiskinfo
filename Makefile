# Makefile for bsdiskinfo project
# Target platform: FreeBSD

LIB_NAME     = libbsdiskinfo.so
CLI_NAME     = bsdiskinfo-cli

CC          ?= cc
CFLAGS      += -O2 -Wall -fPIC -I./include
LDFLAGS     += -shared -lcam

LIB_SRCS     = src/libbsdiskinfo.c
CLI_SRCS     = src/cli.c

TARGETS      = $(LIB_NAME)

.ifndef WITHOUT_CLI
TARGETS     += $(CLI_NAME)
.endif

.PHONY: all clean install

all: $(TARGETS)

$(LIB_NAME): $(LIB_SRCS)
	$(CC) $(CFLAGS) $(LIB_SRCS) $(LDFLAGS) -o $(LIB_NAME)

$(CLI_NAME): $(CLI_SRCS) $(LIB_NAME)
	$(CC) $(CFLAGS) $(CLI_SRCS) -L. -lbsdiskinfo -lcam -Wl,-rpath,. -o $(CLI_NAME)

clean:
	rm -f $(LIB_NAME) $(CLI_NAME)
	$(MAKE) -C modules/lua clean

install: $(LIB_NAME)
	install -m 755 $(LIB_NAME) /usr/local/lib/
	install -m 644 include/bsdiskinfo.h /usr/local/include/

