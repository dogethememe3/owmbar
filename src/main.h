/* Main loop and CLI handling. */
#ifndef OWMBAR_MAIN_H
#define OWMBAR_MAIN_H

#include <signal.h>

/* Sleep for secs seconds, returning early if *wake is set by a signal. */
void sleep_seconds(double secs, volatile sig_atomic_t *wake);

#endif
