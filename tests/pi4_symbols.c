// SPDX-License-Identifier: GPL-3.0-or-later
/* Independent PI4 published test vector: OZ2M's 2013 OZ7IGY table. */
#include "../pi4/pi4-symbols.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>

int main(void) {
   static const char vector[] = "2010033332321212032203220110013130211331"
                                "2013213332123121103202001331323230200213"
                                "3312300302321020210011020223322223100133"
                                "01312130303012202313200211";
   uint8_t symbols[RR_PI4_SYMBOLS];
   assert(strlen(vector) == RR_PI4_SYMBOLS);
   assert(rr_pi4_make_symbols("OZ7IGY", symbols));
   for (unsigned i = 0; i < RR_PI4_SYMBOLS; i++) {
      assert(symbols[i] == (unsigned)(vector[i] - '0'));
   }
   assert(!rr_pi4_make_symbols(NULL, symbols));
   assert(!rr_pi4_make_symbols("", symbols));
   assert(!rr_pi4_make_symbols("OZ7IGY123", symbols));
   assert(!rr_pi4_make_symbols("oz7igy", symbols));
   assert(!rr_pi4_make_symbols("OZ7IGY!", symbols));
   assert(rr_pi4_make_symbols("K1ABC", symbols));
   puts("PASS: OZ7IGY published 146-symbol PI4 vector and strict 38-char alphabet");
   return 0;
}
