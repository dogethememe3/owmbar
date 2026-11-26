CC     ?= cc
CFLAGS ?= -O2 -Wall -Wextra
LDLIBS  = -lssl -lcrypto

.PHONY: all install clean

all: owmbar

owmbar: owmbar.c
	$(CC) $(CFLAGS) -o $@ $< $(LDLIBS)

install: owmbar
	install -Dm755 owmbar "${HOME}/.local/bin/owmbar"

clean:
	rm -f owmbar
