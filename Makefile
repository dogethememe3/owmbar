CC     ?= cc
CFLAGS ?= -O2 -Wall -Wextra
LDLIBS  = -lssl -lcrypto

.PHONY: all install clean

all: owm-weather

owm-weather: owm-weather.c
	$(CC) $(CFLAGS) -o $@ $< $(LDLIBS)

install: owm-weather
	install -Dm755 owm-weather "${HOME}/.local/bin/owm-weather"

clean:
	rm -f owm-weather
