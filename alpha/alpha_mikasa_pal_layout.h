/* Mikasa firmware ABI. Frame offsets below are in bytes; PAL temporary
   register indices are relative to the beginning of the temporary bank. */
#ifndef ALPHA_MIKASA_PAL_LAYOUT_H
#define ALPHA_MIKASA_PAL_LAYOUT_H

enum {
    MIKASA_PT_ENT_INT = 10, MIKASA_PT_ENT_ARITH = 12, MIKASA_PT_ENT_MM = 13,
    MIKASA_PT_ENT_UNA = 14, MIKASA_PT_ENT_SYS = 15, MIKASA_PT_ENT_IF = 16
};

#define INT_K_MASK 0x00424262626e6e6eULL

/* EV4 control and interrupt register fields. MUX1 selects bits in the high
   longword of ICCSR. */
enum {
    ABOX_M_CRD_EN = 1 << 2, ABOX_M_IC_SBUF_EN = 1 << 3,
    ABOX_M_SPE_2 = 1 << 5, ABOX_M_DC_ENA = 1 << 10,
    BC_V_SIZE = 21, BIU_M_OE = 1 << 2, BIU_STAT_M_FILL_ECC = 1 << 8,
    HIRR_M_HWR = 1 << 1, HIRR_M_CRR = 1 << 4, HIRR_M_PC1 = 1 << 8,
    HIRR_M_PC0 = 1 << 9, HIRR_M_SLR = 1 << 13,
    ICCSR_M_PC1 = 1, ICCSR_M_PC0 = 8, ICCSR_M_MUX0 = 0xf00,
    ICCSR_M_MUX1 = 7
};

/* Console save area and its position in PAL impure memory. */
enum {
    CNS_Q_SCRATCH = 0xa0, CNS_Q_BASE = 0x100, CNS_Q_GPR = 0,
    CNS_Q_PT = 0x200, CNS_Q_EXC_ADDR = 0x300, CNS_Q_PS = 0x308,
    CNS_Q_PAL_BASE = 0x310, CNS_Q_HIER = 0x318, CNS_Q_SIRR = 0x320,
    CNS_Q_ICCSR = 0x328, CNS_Q_ABOX_CTL = 0x330, CNS_Q_BIU_CTL = 0x338,
    CNS_Q_SROM_REV = 0x340, CNS_Q_PROC_ID = 0x348, CNS_Q_MEM_SIZE = 0x350,
    CNS_Q_CYCLE_CNT = 0x358, CNS_Q_SIGNATURE = 0x360, CNS_Q_PROC_MASK = 0x368,
    CNS_Q_SYSCTX = 0x370, CNS_K_SIZE = 0x378
};

/* Short and full machine-check logout frames follow the console save area. */
enum {
    LAS_Q_BASE = CNS_Q_BASE + CNS_K_SIZE,
    LAS_L_FRAME = 0, LAS_L_FLAG = 4, LAS_L_CPU = 8, LAS_L_SYS = 12,
    LAS_Q_MCHK_CODE = 0x10, LAS_Q_BIU_STAT = 0x18, LAS_Q_BIU_ADDR = 0x20,
    LAS_Q_DC_STAT = 0x28, LAS_Q_FILL_SYNDROME = 0x30, LAS_Q_FILL_ADDR = 0x38,
    LAS_Q_BC_TAG = 0x40, LAS_K_SIZE = 0x48,
    LAF_Q_BASE = LAS_Q_BASE + LAS_K_SIZE,
    LAF_L_FRAME = 0, LAF_L_FLAG = 4, LAF_L_CPU = 8, LAF_L_SYS = 12,
    LAF_Q_PT0 = 0x10, LAF_Q_EXC_ADDR = 0x110, LAF_Q_PAL_BASE = 0x130,
    LAF_Q_HIER = 0x138, LAF_Q_HIRR = 0x140, LAF_Q_MM_CSR = 0x148,
    LAF_Q_DC_STAT = 0x150, LAF_Q_DC_ADDR = 0x158, LAF_Q_ABOX_CTL = 0x160,
    LAF_Q_BIU_STAT = 0x168, LAF_Q_BIU_ADDR = 0x170, LAF_Q_BIU_CTL = 0x178,
    LAF_Q_FILL_SYNDROME = 0x180, LAF_Q_FILL_ADDR = 0x188, LAF_Q_VA = 0x190,
    LAF_Q_BC_TAG = 0x198, LAF_Q_SYS_BASE = 0x1a0, LAF_K_SIZE = 0x1a0
};

#endif
