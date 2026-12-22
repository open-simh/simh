/* DEC 3000 Model 400 (Sandpiper) TURBOchannel and memory configuration.
   DEC 3000 AXP System Programmer's Manual, chapters 3 through 5. */
#include "alpha_defs.h"
#include "alpha_ev4_ipr.h"
#include "alpha_ev5_defs.h"
#include "alpha_m400.h"

extern UNIT cpu_unit;
extern t_uint64 R[32];
extern uint32 int_req[IPL_HLVL], intr_summ;

static t_uint64 m400_dense (t_uint64 pa)
{
return (pa & 0x10000000) ? (pa & ~0x1fffffffULL) | ((pa & 0xfffffff) >> 1) : pa;
}

static uint32 m400_mcr[4], m400_ioslot, m400_tcconfig, m400_imr;
static uint32 m400_sgmap[32768];
static uint32 m400_error, m400_fadr;
static t_bool m400_fault_locked;
static t_bool m400_hx_pending;

/* Physical option slot 0 is slot 3 in the ASIC's interrupt register. */
#define M400_HX_REQUEST (1u << 3)
#define M400_HX_CPU_SOURCE 0x20000000u

uint32 m400_hx_request (void)
{
return m400_hx_pending ? M400_HX_REQUEST : 0;
}

void m400_hx_irq (t_bool active)
{
m400_hx_pending = active;
int_req[3] &= ~M400_HX_CPU_SOURCE;
if (m400_hx_request () & ~m400_imr)
    int_req[3] |= M400_HX_CPU_SOURCE;
intr_summ = ev4_m300x_intr_summary ();
}

void m400_option_timeout (t_uint64 pa)
{
/* The ASIC decodes six option slots (EK-D3SYS-PM, tables 7 and 65).
   Only slots 3-5 have physical connectors on the 400. An access to
   an unwired slot times out just like one to an empty connector. */
if (pa < 0x100000000ULL || pa >= 0x1c0000000ULL)
    return;
if (m400_error)
    m400_error |= 1u << 19;
m400_error |= 1u << 27;
if (!m400_fault_locked) {
    m400_fadr = (uint32)(m400_dense (pa) >> 2) & 0x7ffffff;
    m400_fault_locked = TRUE;
    }
int_req[4] |= 0x80000000u;
intr_summ = ev4_m300x_intr_summary ();
}

t_bool m400_tc_access (t_uint64 pa, uint32 length, t_uint64 *value, t_bool write, uint32 requests)
{
t_uint64 dense = m400_dense (pa);
uint32 data = write ? (uint32)*value : 0;
uint32 result;

if ((dense & 3) || (length != L_LONG && !(length == L_QUAD && (pa & 0x10000000))))
    return FALSE;
if (dense >= 0x1c2200000ULL && dense < 0x1c2280000ULL) {
    unsigned bank = (dense >> 16) & 7;
    if (bank >= 4)
        return FALSE;
    /* ADDR takes both the bank index and write data from address lines. */
    if (write)
        m400_mcr[bank] = dense & 0xffe0;
    result = m400_mcr[bank];
    }
else if (dense == 0x1c2000000ULL || dense == 0x1c2000020ULL) {
    if (write) {
        /* The alternate address changes V and the byte mask without
           disturbing the slot's DMA and parity configuration. */
        uint32 mask = dense == 0x1c2000020ULL ? 0xf8000000u : 0x07ffffffu;
        m400_ioslot = (m400_ioslot & ~mask) | (data & mask);
        }
    result = m400_ioslot;
    }
else if (dense == 0x1c2000008ULL) {
    if (write)
        m400_tcconfig = data;
    result = m400_tcconfig;
    }
else if (dense == 0x1c2000010ULL || dense == 0x1c2000018ULL) {
    if (write)
        m400_fault_locked = FALSE;
    result = dense == 0x1c2000010ULL ? m400_fadr : 0;
    }
else if ((dense == 0x1c2400000ULL || dense == 0x1c2600000ULL) && !write) {
    result = (pa & 0x10000000) ?
        requests :
        m400_imr;
    result |= m400_error | (requests & M400_TC_RESET_ACTIVE);
    if (dense == 0x1c2600000ULL) {
        m400_error = 0;
        int_req[4] &= ~0x80000000u;
        intr_summ = ev4_m300x_intr_summary ();
        }
    }
else if (pa >= 0x1c2800000ULL && pa < 0x1c2820000ULL && write) {
    m400_imr = data & 63;
    m400_hx_irq (m400_hx_pending);
    return TRUE;
    }
else if (dense >= 0x1c2800000ULL && dense < 0x1c2820000ULL) {
    uint32 *entry = &m400_sgmap[(dense - 0x1c2800000ULL) >> 2];
    if (write) {
        /* Odd parity covers V and the PPN. F injects bad parity. */
        uint32 parity = (data & 0x9ffff0) >> 4;
        parity ^= parity >> 16;
        parity ^= parity >> 8;
        parity ^= parity >> 4;
        parity = (0x9669u >> (parity & 15)) & 1;
        *entry = (data & 0xdffff0) | ((parity ^ ((data >> 22) & 1)) << 21);
        }
    result = *entry;
    }
else
    return FALSE;
if (!write)
    *value = length == L_QUAD ? ((t_uint64)result << 32) | result : result;
return TRUE;
}

/* EK-D3SYS-PM, table 7. The Model 400 connects TCDS and IOCTL to
   slots 6 and 7. Decode their dense and sparse apertures before
   passing the offset to the shared peripheral implementations. */
t_bool m400_peripheral_address (t_uint64 *pa)
{
t_uint64 offset = *pa & 0x1fffffff;
if (*pa < 0x1c0000000ULL || *pa >= 0x200000000ULL ||
    (offset >= 0x02000000 && offset < 0x10000000) || offset >= 0x14000000)
    return FALSE;
*pa -= 0x40000000;
return TRUE;
}

void m400_reset (void)
{
m400_error = m400_fadr = m400_ioslot = m400_imr = 0;
m400_hx_irq (FALSE);
m400_fault_locked = FALSE;
m400_tcconfig = 0x16;
memset (m400_mcr, 0, sizeof (m400_mcr));
}

void m400_configure_memory (void)
{
uint32 i, bank_mb = MEMSIZE > (128u << 20) ? 128 : 32;
uint32 banks = (MEMSIZE >> 20) / bank_mb;
uint32 mask = (bank_mb / 8 - 1) << 5;

/* SROM maps four logical banks before entering SYSROM. MCR<15:9>
   compares the base in 8 MB units and MCR<8:5> masks the low bits.
   Park unused banks above installed memory (EK-D3SYS-PM, 4.1.4). */
for (i = 0; i < 4; ++i)
    m400_mcr[i] = i < banks ? ((i * bank_mb / 8) << 9) | mask : 0xe000;

/* SYSROM also expects the SROM bank map in R24 (one byte of
   populated banks per size, largest first) and the size code in
   bits 7:6 of each bank's byte in R28. */
R[24] = ((1u << banks) - 1) << (bank_mb == 128 ? 0 : 8);
R[28] = 0;
for (i = 0; i < banks; ++i)
    R[28] |= (bank_mb == 128 ? 0xc0u : 0x80u) << (8 * i);
}

/* TC slot 6 supplies a virtual DMA byte address when IOSLOT.S is set. */
t_bool m400_scsi_page (t_uint64 bus, t_uint64 *pa, uint32 *span)
{
uint32 shift = (m400_tcconfig & 0x100) ? 9 : 13;
uint32 mask = (1u << shift) - 1;
*span = mask + 1 - (bus & mask);
if (m400_ioslot & (1u << 18)) {
    uint32 entry = m400_sgmap[(bus >> shift) & 0x7fff];
    if (!(entry & (1u << 23)) || (entry & (1u << 22))) {
        m400_error |= (entry & (1u << 23)) ? (1u << 31) : (1u << 30);
        int_req[4] |= 0x80000000u;
        intr_summ = ev4_m300x_intr_summary ();
        return FALSE;
        }
    *pa = ((t_uint64)((entry >> 4) & 0x1ffff) << shift) | (bus & mask);
    }
else
    *pa = bus;
return *pa < MEMSIZE;
}
