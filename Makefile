CC     ?= cc
CFLAGS ?= -O2 -Wall -Wextra
LDLIBS  = -lssl -lcrypto

.PHONY: all install clean

all: owmbar

owmbar: owmbar.c
	$(CC) $(CFLAGS) -o $@ $< $(LDLIBS)

install: owmbar
	install -Dm755 owmbar "${HOME}/.local/bin/owmbar"
	install -Dm644 owmbar.1 "${HOME}/.local/share/man/man1/owmbar.1"

clean:
	rm -f owmbar
