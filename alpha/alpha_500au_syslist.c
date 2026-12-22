/* alpha_500au_syslist.c: Alpha device list for 500au

   Copyright (c) 2003-2006, Robert M Supnik

   Permission is hereby granted, free of charge, to any person obtaining a
   copy of this software and associated documentation files (the "Software"),
   to deal in the Software without restriction, including without limitation
   the rights to use, copy, modify, merge, publish, distribute, sublicense,
   and/or sell copies of the Software, and to permit persons to whom the
   Software is furnished to do so, subject to the following conditions:

   The above copyright notice and this permission notice shall be included in
   all copies or substantial portions of the Software.

   THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
   IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
   FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT.  IN NO EVENT SHALL
   ROBERT M SUPNIK BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER LIABILITY, WHETHER
   IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM, OUT OF OR IN
   CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE SOFTWARE.

   Except as contained in this notice, the name of Robert M Supnik shall not be
   used in advertising or otherwise to promote the sale, use or other dealings
   in this Software without prior written authorization from Robert M Supnik.
*/

#include "alpha_defs.h"

extern DEVICE cpu_dev;
extern DEVICE tlb_dev;
extern DEVICE ev5pal_dev;
extern DEVICE rom_dev;
extern DEVICE m300x_dev;
extern DEVICE es40_dev;
extern DEVICE tcds_dev;
extern DEVICE m300x_lance_dev;
extern DEVICE mikasa_dev;
extern DEVICE wss_dev;
extern DEVICE mikasa_eth_dev;
extern DEVICE dva_dev;
extern DEVICE dka0_dev;
extern DEVICE dka100_dev;
extern DEVICE dka200_dev;
extern DEVICE dka300_dev;
extern DEVICE dka400_dev;
extern DEVICE dka500_dev;
extern DEVICE dka600_dev;

/* SCP data structures and interface routines

   sim_name             simulator name
   sim_devices          array of pointers to simulated devices
*/

char sim_name[] = "Alpha";

DEVICE *sim_devices[] = { 
    &cpu_dev,
    &tlb_dev,
    &ev5pal_dev,
    &m300x_dev,
    &es40_dev,
    &tcds_dev,
    &m300x_lance_dev,
    &mikasa_dev,
    &mikasa_eth_dev,
    &wss_dev,
    &rom_dev,
    &dva_dev,
    &dka0_dev,
    &dka100_dev,
    &dka200_dev,
    &dka300_dev,
    &dka400_dev,
    &dka500_dev,
    &dka600_dev,
    NULL
    };

