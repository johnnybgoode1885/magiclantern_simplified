#pragma once
typedef unsigned char film_grid[729][3];
#include "stocks.h"
#include "recipes.h"

#ifdef MODULE
/* Only the GPL model grids and MIT controls are linked into the camera module. */
extern film_grid film_card[70];
#define GRID_spektrafilm(row,slot) film_card[slot]
#define GRID_patdavid(row,slot) film_card[slot]
#else
/* Host-only tests need the reference values without a card or a build step. */
static const unsigned char spektrafilm[] = {
#include "data/spektrafilm.csv"
};
static const unsigned char patdavid[] = {
#include "data/patdavid.csv"
};
_Static_assert(sizeof(spektrafilm) == 17 * sizeof(film_grid), "spektrafilm table size");
_Static_assert(sizeof(patdavid) == 53 * sizeof(film_grid), "Pat David table size");
#define GRID_spektrafilm(row,slot) ((const unsigned char (*)[3])(spektrafilm + (row)*sizeof(film_grid)))
#define GRID_patdavid(row,slot) ((const unsigned char (*)[3])(patdavid + (row)*sizeof(film_grid)))
#endif
#define GRID_model(row,slot) model[row]
#define LOOK(source,row,slot) GRID_##source(row,slot)
static const struct stock {
    const char *name;
    int halation, kelvin;
    const unsigned char (*rgb)[3];
} stocks[] = {
#include "catalog.h"
};
_Static_assert(sizeof(stocks)/sizeof(*stocks) == 79, "saved stock indices");
#undef LOOK
#undef GRID_model
#undef GRID_spektrafilm
#undef GRID_patdavid
