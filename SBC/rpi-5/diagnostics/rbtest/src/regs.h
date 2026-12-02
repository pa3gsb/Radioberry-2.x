/* radioberry-diag: registermap van de test-gateware.
 * Houd dit synchroon met gateware/rtl/rbdiag_pkg.sv. */
#ifndef RBTEST_REGS_H
#define RBTEST_REGS_H

#define RB_MAGIC        0x52425431u  /* "RBT1" */

#define REG_ID          0x00
#define REG_VERSION     0x01         /* bit 31 = CL025, 15..8 major, 7..0 minor */
#define REG_SCRATCH     0x02
#define REG_CLKSTAT     0x03         /* gray-tellers: 31..24 pin 54, 23..16 pin 53, 15..8 pin 69, 7..0 pin 71 */
#define REG_CTRL        0x04
#define REG_GATE        0x05         /* gate-lengte in Pi-klokperioden */
#define REG_MEASURE     0x06         /* schrijven: start; lezen: bit 0 klaar, bit 8 PLL-lock */
#define REG_CNT53       0x08         /* 0x08..0x0C: pin 53, 69, 71, PLL c0, PLL c1 */
#define REG_AD_CMD      0x10         /* bit 15 R/W, 12..8 adres, 7..0 data; schrijven = start */
#define REG_AD_RES      0x11         /* bit 31 bezig, 7..0 gelezen byte */
#define REG_AD_PINS     0x12         /* bit 0 RESET (1 = los), bit 1 MODE */
#define REG_CESTAT      0x07         /* bit 1 = CE1, bit 0 = CE0 bij start frame */
#define REG_LB_CTRL     0x20         /* databustest: bit 1..0 modus, bit 4 checker aan */
#define REG_LB_PAT      0x21
#define REG_LB_WORDS    0x22
#define REG_LB_ERRS     0x23
#define REG_LB_BITS     0x24         /* 11..0 foutbits, 27..16 laatste woord */
#define REG_LB_CLR      0x26
#define REG_CAP_CTRL    0x28         /* RX-opname: schrijven = start; lezen: bit 0 klaar */
#define REG_CAP_ADDR    0x29
#define REG_CAP_DATA    0x2A         /* 11..0 sample n, 27..16 sample n+1; daarna positie + 1 */
#define REG_TX_NCO      0x30         /* fase-stap per woord: f = inc * 76,8 MHz / 2^32 */
#define REG_IO_OUT      0x31         /* bit 0 PTT intern, 1 PTT extern, 2 env PA, 3 env bias */
#define REG_IO_IN       0x32         /* bit 0 tip, 1 ring, 2 CW L, 3 CW R; 7..4 teruggelezen uitgangen */
#define REG_TX_AMP      0x33
#define REG_PIN_DIR     0x18         /* per BCM-nummer: 1 = FPGA stuurt */
#define REG_PIN_IO      0x19         /* schrijven: uitgangswaarde, lezen: niveau */

#define CTRL_PINTEST    (1u << 0)
#define CTRL_PLLRST     (1u << 1)
#define MEASURE_DONE    (1u << 0)
#define MEASURE_LOCK    (1u << 8)
#define AD_RES_BUSY     (1u << 31)
#define AD_PIN_RESETN   (1u << 0)
#define AD_PIN_MODE     (1u << 1)
#define AD_PIN_TXQUIETN (1u << 2)
#define LB_MODE_OFF     0u
#define LB_MODE_FIXED   1u
#define LB_MODE_ALT     2u
#define LB_MODE_COUNT   3u
#define LB_MODE_NCO     4u
#define LB_ENABLE       (1u << 4)

/* Klokmonitor: de gray-teller telt per 2^16 klokperioden. */
#define CLKSTAT_SHIFT   16

/* Pennentest: BCM2,3,4,5,12,13,16,17,18,19,20,21,23,25 (DCLK/BCM24 is in PS-modus geen I/O) */
#define PIN_MASK        0x02BF303Cu
#define PIN_OUTMASK     0x02BF302Cu  /* BCM4 is aan FPGA-kant alleen ingang */

#define VERSION_CL025   (1u << 31)

/* Frame: 1 byte commando (bit 7 = lezen) + 4 bytes data, MSB eerst. SPI-mode 3. */
#define SPI_FRAME_LEN   5
#define SPI_CMD_READ    0x80u

#endif
