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
BASHCOMPLETIONDIR = $(DESTDIR)$(PREFIX)/share/bash-completion/completions
ZSHCOMPLETIONDIR  = $(DESTDIR)$(PREFIX)/share/zsh/site-functions
FISHCOMPLETIONDIR = $(DESTDIR)$(PREFIX)/share/fish/vendor_completions.d

.PHONY: all install uninstall clean check check-completions

all: owmbar

OWMBAR_SRCS = src/main.c src/fetch.c src/icons.c src/country.c src/json.c \
        src/net.c src/config.c src/location.c src/forecast.c src/time.c \
        src/str.c src/tooltip.c src/forecast_table.c

owmbar: $(OWMBAR_SRCS) $(wildcard src/*.h)
	$(CC) $(CFLAGS) $(HARDEN_CFLAGS) -o $@ $(OWMBAR_SRCS) $(LDFLAGS) $(HARDEN_LDFLAGS) $(LDLIBS)

check:
	$(CC) $(CFLAGS) $(HARDEN_CFLAGS) -Wno-unused-function -Wno-unused-variable -o owmbar-test tests/tests.c $(LDFLAGS) $(HARDEN_LDFLAGS) $(LDLIBS) && ./owmbar-test

install: owmbar owmbar.1
	install -d $(BINDIR)
	install -m 755 owmbar $(BINDIR)/owmbar
	install -d $(MAN1DIR)
	install -m 644 owmbar.1 $(MAN1DIR)/owmbar.1
	install -d $(BASHCOMPLETIONDIR)
	install -m 644 completions/owmbar.bash $(BASHCOMPLETIONDIR)/owmbar.bash
	install -d $(ZSHCOMPLETIONDIR)
	install -m 644 completions/_owmbar.zsh $(ZSHCOMPLETIONDIR)/_owmbar
	install -d $(FISHCOMPLETIONDIR)
	install -m 644 completions/owmbar.fish $(FISHCOMPLETIONDIR)/owmbar.fish

uninstall:
	rm -f $(BINDIR)/owmbar
	rm -f $(MAN1DIR)/owmbar.1
	rm -f $(BASHCOMPLETIONDIR)/owmbar.bash
	rm -f $(ZSHCOMPLETIONDIR)/_owmbar
	rm -f $(FISHCOMPLETIONDIR)/owmbar.fish

check-completions:
	@for shell in "bash completions/owmbar.bash" "zsh completions/_owmbar.zsh" "fish completions/owmbar.fish"; do \
		set -- $$shell; \
		if command -v "$$1" >/dev/null 2>&1; then \
			$$1 -n "$$2" || exit 1; \
		else \
			echo "note: $$1 not installed, skipping syntax check of $$2"; \
		fi; \
	done

clean:
	rm -f owmbar owmbar-test
