ifeq ($(origin CC),default)
CC      = cc
endif
CFLAGS  ?= -O2 -Wall -Wextra -Wformat=2 -Wvla -Wstrict-prototypes \
           -Wmissing-prototypes -Wpointer-arith -Wwrite-strings -Wshadow \
           -Wuninitialized -Wmaybe-uninitialized \
           -Werror=uninitialized -Werror=maybe-uninitialized
HARDEN_CFLAGS  = -fstack-protector-strong -fstack-clash-protection -fcf-protection \
                 -D_FORTIFY_SOURCE=2 -fPIE
HARDEN_LDFLAGS = -pie -Wl,-z,relro -Wl,-z,now
LDLIBS  = -lssl -lcrypto -pthread -lm

PREFIX  ?= /usr/local
DESTDIR ?=
BINDIR  = $(DESTDIR)$(PREFIX)/bin
MANDIR  = $(DESTDIR)$(PREFIX)/share/man
MAN1DIR = $(MANDIR)/man1

.PHONY: all install uninstall clean check

all: owmbar

owmbar: src/main.c src/fetch.c src/icons.c src/country.c src/json.c src/net.c \
        src/config.c src/location.c src/forecast.c src/time.c src/str.c \
        src/tooltip.c src/forecast_table.c
	$(CC) $(CFLAGS) $(HARDEN_CFLAGS) -o $@ $^ $(LDFLAGS) $(HARDEN_LDFLAGS) $(LDLIBS)

check:
	$(CC) $(CFLAGS) $(HARDEN_CFLAGS) -Wno-unused-function -Wno-unused-variable -o owmbar-test tests/tests.c $(LDFLAGS) $(HARDEN_LDFLAGS) $(LDLIBS) && ./owmbar-test

install: owmbar owmbar.1
	install -d $(BINDIR)
	install -m 755 owmbar $(BINDIR)/owmbar
	install -d $(MAN1DIR)
	install -m 644 owmbar.1 $(MAN1DIR)/owmbar.1

uninstall:
	rm -f $(BINDIR)/owmbar
	rm -f $(MAN1DIR)/owmbar.1

clean:
	rm -f owmbar owmbar-test
