// SPDX-License-Identifier: GPL-3.0-or-later
/* IFKP (2015, Dave Freese W1HKJ) and FSQ (Murray Greenman ZL1BPU)
 * receive-code tables adapted from fldigi's ifkp_varicode.cxx and
 * fsq_varicode.cxx, licensed GPL version 3 or later.
 * Only the character decoder tables live here. No TX support.
 */
#ifndef RR_IFKPLUS_VARICODE_H
#define RR_IFKPLUS_VARICODE_H
#include <stdint.h>

static const int16_t rr_ifkp_single[29] = {0,   97,  98,  99,  100, 101, 102, 103, 104, 105, 106, 107, 108, 109, 110,
                                           111, 112, 113, 114, 115, 116, 117, 118, 119, 120, 121, 122, 46,  32};
static const int16_t rr_fsq_single[29] = {32,  97,  98,  99,  100, 101, 102, 103, 104, 105, 106, 107, 108, 109, 110,
                                          111, 112, 113, 114, 115, 116, 117, 118, 119, 120, 121, 122, 46,  10};
static const int16_t rr_ifkp_suffix[29][3] = {
   {64, 126, 61}, {65, 49, 91},  {66, 50, 92},  {67, 51, 93},  {68, 52, 94},  {69, 53, 95}, {70, 54, 123}, {71, 55, 124}, {72, 56, 125}, {73, 57, 96},
   {74, 48, 177}, {75, 33, 247}, {76, 34, 176}, {77, 35, 215}, {78, 36, 163}, {79, 37, -1}, {80, 38, -1},  {81, 39, -1},  {82, 40, -1},  {83, 41, -1},
   {84, 42, -1},  {85, 43, -1},  {86, 45, -1},  {87, 47, -1},  {88, 58, -1},  {89, 59, -1}, {90, 60, -1},  {44, 62, 8},   {63, 10, 127},
};
static const int16_t rr_fsq_suffix[29][3] = {
   {64, 126, 61}, {65, 49, 91},  {66, 50, 92},  {67, 51, 93},  {68, 52, 94},  {69, 53, 95}, {70, 54, 123}, {71, 55, 124}, {72, 56, 125}, {73, 57, 96},
   {74, 48, 177}, {75, 33, 247}, {76, 34, 176}, {77, 35, 215}, {78, 36, 163}, {79, 37, -1}, {80, 38, -1},  {81, 39, -1},  {82, 40, -1},  {83, 41, -1},
   {84, 42, -1},  {85, 43, -1},  {86, 45, -1},  {87, 47, -1},  {88, 58, -1},  {89, 59, -1}, {90, 60, -1},  {44, 62, 8},   {63, 0, 127},
};

static inline int rr_ifkplus_decode(int fsq, unsigned initial, unsigned ending) {
   if (initial >= 29) {
      return -1;
   }
   if (ending < 29) {
      return fsq ? rr_fsq_single[initial] : rr_ifkp_single[initial];
   }
   if (ending > 31) {
      return -1;
   }
   return fsq ? rr_fsq_suffix[initial][ending - 29] : rr_ifkp_suffix[initial][ending - 29];
}
#endif
