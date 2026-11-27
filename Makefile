ifeq ($(origin CC),default)
CC      = cc
endif
CFLAGS  ?= -O2 -Wall -Wextra -Wformat=2 -Wvla -Wstrict-prototypes \
           -Wmissing-prototypes -Wpointer-arith -Wwrite-strings -Wshadow
HARDEN_CFLAGS  = -fstack-protector-strong -fstack-clash-protection -fcf-protection \
                 -D_FORTIFY_SOURCE=2 -fPIE
HARDEN_LDFLAGS = -pie -Wl,-z,relro -Wl,-z,now
LDLIBS  = -lssl -lcrypto -pthread

.PHONY: all install clean

all: owmbar

owmbar: owmbar.c
	$(CC) $(CFLAGS) $(HARDEN_CFLAGS) -o $@ $< $(LDFLAGS) $(HARDEN_LDFLAGS) $(LDLIBS)

install: owmbar
	install -Dm755 owmbar "${HOME}/.local/bin/owmbar"
	install -Dm644 owmbar.1 "${HOME}/.local/share/man/man1/owmbar.1"

clean:
	rm -f owmbar
