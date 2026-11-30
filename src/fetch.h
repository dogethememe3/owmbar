/* Fetch from the API and print one line of JSON (success or error). */
#ifndef OWMBAR_FETCH_H
#define OWMBAR_FETCH_H

#include "config.h"

/* Set by main from the --no-errors flag; suppresses all error output. */
extern int no_errors;

void do_fetch(const struct config *cfg, int fahrenheit, int use24);
void emit_error(int plain, const char *reason);

#endif
