/* Forecast table rendering inside the tooltip. */
#ifndef OWMBAR_FORECAST_TABLE_H
#define OWMBAR_FORECAST_TABLE_H

#include <stddef.h>
#include "tooltip.h"

/* Maximum rendered width of a forecast table line, in columns; keeps lines
 * from wrapping in the tooltip and breaking the grid. */
#define FORECAST_TABLE_MAX_WIDTH 60

/* ndays is clamped to 5 (the table's column capacity) and a non-positive
 * ndays is a no-op; days must be valid for the first ndays entries. */
int append_forecast_table(char *tip, size_t tip_sz, int tl,
                           const struct day_forecast *days, int ndays,
                           int use24, const struct config *cfg,
                           const struct weather *w);

#endif
