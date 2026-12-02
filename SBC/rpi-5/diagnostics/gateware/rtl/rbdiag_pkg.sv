// radioberry-diag: gedeelde definities van de registermap.
// Houd dit synchroon met rbtest/src/regs.h.

package rbdiag_pkg;

  localparam logic [31:0] RB_MAGIC   = 32'h5242_5431;   // "RBT1"
  localparam logic [7:0]  VER_MAJOR  = 8'd0;
  localparam logic [7:0]  VER_MINOR  = 8'd6;

  // Registeradressen (7 bits)
  localparam logic [6:0] A_ID      = 7'h00;
  localparam logic [6:0] A_VERSION = 7'h01;
  localparam logic [6:0] A_SCRATCH = 7'h02;
  localparam logic [6:0] A_CLKSTAT = 7'h03;  // 4 x 8-bit gray-teller per klok
  localparam logic [6:0] A_CTRL    = 7'h04;
  localparam logic [6:0] A_GATE    = 7'h05;  // gate-lengte in Pi-klokperioden
  localparam logic [6:0] A_MEASURE = 7'h06;  // schrijven: start; lezen: bit 0 klaar, bit 8 PLL-lock
  localparam logic [6:0] A_CESTAT  = 7'h07;
  localparam logic [6:0] A_CNT53   = 7'h08;  // tellerstanden van de laatste meting
  localparam logic [6:0] A_CNT69   = 7'h09;
  localparam logic [6:0] A_CNT71   = 7'h0A;
  localparam logic [6:0] A_CNTPLL0 = 7'h0B;  // test-PLL c1 (153,6 MHz, clk_2x)
  localparam logic [6:0] A_CNTPLL1 = 7'h0C;  // test-PLL c3 (~10 MHz, clk_internal)
  localparam logic [6:0] A_AD_CMD  = 7'h10;  // AD9866: bit 15 R/W, 12..8 adres, 7..0 data; schrijven = start
  localparam logic [6:0] A_AD_RES  = 7'h11;  // bit 31 bezig, 7..0 gelezen byte
  localparam logic [6:0] A_AD_PINS = 7'h12;  // bit 0 RESET (1 = loslaten), bit 1 MODE, bit 2 TXQUIET_n
  localparam logic [6:0] A_LB_CTRL = 7'h20;  // databustest: bit 1..0 modus, bit 4 checker aan
  localparam logic [6:0] A_LB_PAT  = 7'h21;  // 12-bit patroon
  localparam logic [6:0] A_LB_WORDS= 7'h22;  // aantal gecontroleerde woorden
  localparam logic [6:0] A_LB_ERRS = 7'h23;  // aantal foute woorden
  localparam logic [6:0] A_LB_BITS = 7'h24;  // 11..0 foutbits (OR), 27..16 laatst ontvangen woord
  localparam logic [6:0] A_LB_CLR  = 7'h26;  // schrijven: statistiek wissen
  localparam logic [6:0] A_CAP_CTRL= 7'h28;  // RX-opname: schrijven = start; lezen: bit 0 klaar
  localparam logic [6:0] A_CAP_ADDR= 7'h29;  // leespositie (0..8191, twee samples per adres)
  localparam logic [6:0] A_CAP_DATA= 7'h2A;  // lezen: 11..0 sample n, 27..16 sample n+1; daarna positie + 1
  localparam logic [6:0] A_TX_NCO  = 7'h30;  // TX-toon: fase-stap per woord (f = inc * 76,8 MHz / 2^32)
  localparam logic [6:0] A_IO_OUT  = 7'h31;  // bit 0 PTT intern, 1 PTT extern, 2 env PA, 3 env bias
  localparam logic [6:0] A_IO_IN   = 7'h32;  // bit 0 tip, 1 ring, 2 CW L, 3 CW R; 7..4 terug-gelezen uitgangen
  localparam logic [6:0] A_TX_AMP  = 7'h33;  // TX-toon: amplitude 0..2047
  localparam logic [6:0] A_PIN_DIR = 7'h18;  // per BCM-nummer: 1 = FPGA stuurt
  localparam logic [6:0] A_PIN_IO  = 7'h19;  // schrijven: uitgangswaarde, lezen: niveau

  // CTRL-bits
  localparam int CTRL_PINTEST = 0;
  localparam int CTRL_PLLRST  = 1;  // test-PLL in reset

  // Pi-lijnen in de pennentest, als bitmasker op BCM-nummer.
  // BCM2,3,4,5,12,13,16,17,18,19,20,21,23,25. BCM6 (Pi-klok) zit er niet in:
  // die wordt in laag 3 als klok getest. BCM24 (DCLK) ook niet: in passive
  // serial blijft DCLK een configuratiepin en is hij geen gewone I/O.
  // Laag 1 test DCLK al bij het laden.
  localparam logic [31:0] PIN_MASK    = 32'h02BF_303C;
  // Waarvan de FPGA kan sturen (BCM4 komt op klokingang 55: alleen ingang).
  localparam logic [31:0] PIN_OUTMASK = 32'h02BF_302C;

endpackage
