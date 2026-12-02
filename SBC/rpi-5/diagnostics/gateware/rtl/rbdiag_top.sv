// radioberry-diag: top-level van de test-gateware.
//
// v0.6 (fase 5b):
//   - SPI-registerbank (laag 2), alleen op SCLK;
//   - klokmonitors op de Pi-klok (pin 54) en de AD9866-klokken (53, 69, 71);
//   - heartbeats naar de Pi: BCM23 uit de Pi-klok, BCM16 uit CLKOUT1 (pin 53);
//   - pennentest: 14 Pi-lijnen als kale GPIO, per BCM-nummer aan te sturen;
//   - AD9866: SPI-master met read-back via SDO, RESET en MODE vanuit een register;
//   - frequentietellers (gate op de Pi-klok) op pin 53, 69, 71 en de test-PLL;
//   - databustest: 12-bit woorden over TX[5:0] -> digitale loopback -> RX[5:0];
//   - RX-opname: 16384 ruwe ADC-samples in blok-RAM, uit te lezen via SPI;
//   - TX-toon uit een NCO, en de Radioberry-I/O (PTT, envelope, CW, phone).
// Alle niet-gebruikte pinnen blijven ingang met zwakke pull-up (general.tcl).

module rbdiag_top
  import rbdiag_pkg::*;
(
  // SPI0 van de Pi
  input  wire       pi_spi_sck,
  input  wire       pi_spi_mosi,
  output wire       pi_spi_miso,
  input  wire [1:0] pi_spi_ce,

  // Klokken
  input  wire       pi_rx_clk,             // BCM6, GPCLK2, pin 54
  input  wire       rffe_ad9866_clk76p8,   // CLKOUT1, pin 53
  input  wire       rffe_ad9866_clkout1b,  // CLKOUT1, pin 69
  input  wire       rffe_ad9866_rxclk,     // RXCLK, pin 71

  // Pi-lijnen voor de pennentest (en heartbeats)
  inout  wire       pi_i2c_sda,            // BCM2
  inout  wire       pi_i2c_scl,            // BCM3
  input  wire       pi_tx_clk,             // BCM4 (klokingang 55: alleen ingang)
  inout  wire       pi_tx_data,            // BCM5
  inout  wire       pi_tx_ready,           // BCM12
  inout  wire       pi_cwr,                // BCM13 (DATA0)
  inout  wire       pi_spare1,             // BCM16, heartbeat AD9866-klok
  inout  wire       pi_cwl,                // BCM17
  inout  wire [3:0] pi_rx_data,            // BCM18..21
  inout  wire       pi_spare0,             // BCM23, heartbeat Pi-klok
  inout  wire       pi_rx_samples,         // BCM25

  // AD9866
  output wire       rffe_ad9866_txquiet_n,
  output wire       rffe_ad9866_rst_n,
  output wire       rffe_ad9866_mode,
  output wire       rffe_ad9866_sen_n,
  output wire       rffe_ad9866_sclk,
  output wire       rffe_ad9866_sdio,
  input  wire       rffe_ad9866_sdo,
  output wire [5:0] rffe_ad9866_tx,
  output wire       rffe_ad9866_txsync,
  input  wire [5:0] rffe_ad9866_rx,
  input  wire       rffe_ad9866_rxsync,

  // Radioberry-I/O
  inout  wire       io_pa_inttr,
  inout  wire       io_pa_exttr,
  inout  wire       io_pwr_envpa,
  inout  wire       io_pwr_envbias,
  input  wire       io_phone_tip,
  input  wire       io_phone_ring,
  input  wire       io_cwl,
  input  wire       io_cwr
);

`ifdef RBDIAG_CL025
  localparam logic IS_CL025 = 1'b1;
`else
  localparam logic IS_CL025 = 1'b0;
`endif

  // RESET, MODE en TXQUIET_n komen uit register AD_PINS. Standaard: RESET los,
  // full-duplex en TXQUIET_n laag (TxDAC/IAMP uit, er wordt niets uitgezonden).
  logic [2:0] ad_pins;
  assign rffe_ad9866_txquiet_n = ad_pins[2];
  assign rffe_ad9866_rst_n = ad_pins[0];
  assign rffe_ad9866_mode  = ad_pins[1];

  // --- Klokmonitors --------------------------------------------------------
  logic [7:0] g_pi, g_53, g_69, g_71;
  logic       hb_pi, hb_ad;

  clk_activity #(.W(24), .HB(19)) u_act_pi (.clk(pi_rx_clk),            .gray(g_pi), .heartbeat(hb_pi));
  clk_activity #(.W(24), .HB(22)) u_act_53 (.clk(rffe_ad9866_clk76p8),  .gray(g_53), .heartbeat(hb_ad));
  clk_activity #(.W(24), .HB(22)) u_act_69 (.clk(rffe_ad9866_clkout1b), .gray(g_69), .heartbeat());
  clk_activity #(.W(24), .HB(22)) u_act_71 (.clk(rffe_ad9866_rxclk),    .gray(g_71), .heartbeat());

  // --- Registerbank ----------------------------------------------------------
  logic        miso, miso_oe;
  logic [31:0] ctrl, pin_dir, pin_out, pin_in;
  logic [31:0] gate_len;
  logic        meas_req_tgl, meas_done_tgl, gate;
  logic [4:0][31:0] cnt;
  logic [15:0] ad_cmd;
  logic        ad_req_tgl, ad_busy, ad_done_tgl;
  logic [7:0]  ad_rdata;
  logic        pll_c0, pll_c1, pll_c2, pll_c3, pll_c4, pll_locked;
  logic [31:0] lb_ctrl, lb_words, lb_errs;
  logic [11:0] lb_pat, lb_bits, lb_last;
  logic        lb_clr_tgl;
  logic [11:0] rx_word;
  logic        rx_valid;
  logic        cap_req_tgl, cap_done_tgl;
  logic [12:0] cap_raddr;
  logic [23:0] cap_rdata;
  logic [31:0] nco_inc;
  logic [11:0] nco_amp;
  logic [3:0]  io_out;

  spi_regs #(.IS_CL025(IS_CL025)) u_regs (
    .sck           (pi_spi_sck),
    .mosi          (pi_spi_mosi),
    .ce0_n         (pi_spi_ce[0]),
    .ce1_n         (pi_spi_ce[1]),
    .miso          (miso),
    .miso_oe       (miso_oe),
    .clkstat_async ({g_pi, g_53, g_69, g_71}),
    .pin_in_async  (pin_in),
    .cnt_async     (cnt),
    .meas_done_tgl (meas_done_tgl),
    .pll_locked    (pll_locked),
    .ad_busy_async (ad_busy),
    .ad_done_tgl   (ad_done_tgl),
    .ad_rdata_async(ad_rdata),
    .lb_words_async(lb_words),
    .lb_errs_async (lb_errs),
    .lb_bits_async (lb_bits),
    .lb_last_async (lb_last),
    .cap_done_tgl  (cap_done_tgl),
    .cap_rdata     (cap_rdata),
    .io_in_async   ({io_pwr_envbias, io_pwr_envpa, io_pa_exttr, io_pa_inttr,
                     io_cwr, io_cwl, io_phone_ring, io_phone_tip}),
    .ctrl          (ctrl),
    .pin_dir       (pin_dir),
    .pin_out       (pin_out),
    .gate_len      (gate_len),
    .meas_req_tgl  (meas_req_tgl),
    .ad_cmd        (ad_cmd),
    .ad_req_tgl    (ad_req_tgl),
    .ad_pins       (ad_pins),
    .lb_ctrl       (lb_ctrl),
    .lb_pat        (lb_pat),
    .lb_clr_tgl    (lb_clr_tgl),
    .cap_req_tgl   (cap_req_tgl),
    .cap_raddr     (cap_raddr),
    .nco_inc       (nco_inc),
    .nco_amp       (nco_amp),
    .io_out        (io_out)
  );

  // Uitgangen worden altijd gestuurd (standaard 0 = inactief) en via de
  // ingangsbuffer van dezelfde pin teruggelezen.
  assign io_pa_inttr    = io_out[0];
  assign io_pa_exttr    = io_out[1];
  assign io_pwr_envpa   = io_out[2];
  assign io_pwr_envbias = io_out[3];

  assign pi_spi_miso = miso_oe ? miso : 1'bz;

  // --- Test-PLL op CLKOUT1 (pin 53) ------------------------------------------
  adpll_test u_pll (
    .inclk0 (rffe_ad9866_clk76p8),
    .areset (ctrl[CTRL_PLLRST]),
    .c0     (pll_c0),
    .c1     (pll_c1),
    .c2     (pll_c2),
    .c3     (pll_c3),
    .c4     (pll_c4),
    .locked (pll_locked)
  );

  // --- Databustest (op clk_2x = PLL c1, zoals de normale gateware) -------------
  ad_loopback u_lb (
    .clk_2x     (pll_c1),
    .mode       (lb_ctrl[2:0]),
    .nco_inc    (nco_inc),
    .nco_amp    (nco_amp),
    .pat        (lb_pat),
    .enable     (lb_ctrl[4]),
    .clr_toggle (lb_clr_tgl),
    .ad_tx      (rffe_ad9866_tx),
    .ad_txsync  (rffe_ad9866_txsync),
    .ad_rx      (rffe_ad9866_rx),
    .ad_rxsync  (rffe_ad9866_rxsync),
    .words      (lb_words),
    .errors     (lb_errs),
    .errbits    (lb_bits),
    .last       (lb_last),
    .rx_word_o  (rx_word),
    .rx_valid_o (rx_valid)
  );

  rx_capture u_cap (
    .clk_2x       (pll_c1),
    .rx_word      (rx_word),
    .rx_valid     (rx_valid),
    .start_toggle (cap_req_tgl),
    .done_toggle  (cap_done_tgl),
    .rclk         (pi_spi_sck),
    .raddr        (cap_raddr),
    .rdata        (cap_rdata)
  );

  // --- Frequentietellers -----------------------------------------------------
  gate_gen u_gate (
    .clk         (pi_rx_clk),
    .req_toggle  (meas_req_tgl),
    .gate_len    (gate_len),
    .gate        (gate),
    .done_toggle (meas_done_tgl)
  );

  edge_count u_cnt53 (.clk(rffe_ad9866_clk76p8),  .gate(gate), .count(cnt[0]));
  edge_count u_cnt69 (.clk(rffe_ad9866_clkout1b), .gate(gate), .count(cnt[1]));
  edge_count u_cnt71 (.clk(rffe_ad9866_rxclk),    .gate(gate), .count(cnt[2]));
  edge_count u_cntp0 (.clk(pll_c1),               .gate(gate), .count(cnt[3]));  // 153,6 MHz
  edge_count u_cntp1 (.clk(pll_c3),               .gate(gate), .count(cnt[4]));  // ~10 MHz

  // --- AD9866 SPI-master (Pi-klokdomein) ---------------------------------------
  logic [2:0] adreq_s  = 3'b000;
  logic       adbusy_d = 1'b0;
  logic       ad_start;
  initial ad_done_tgl = 1'b0;

  always_ff @(posedge pi_rx_clk) begin
    adreq_s  <= {adreq_s[1:0], ad_req_tgl};
    adbusy_d <= ad_busy;
    if (adbusy_d && !ad_busy)
      ad_done_tgl <= ~ad_done_tgl;
  end
  assign ad_start = adreq_s[2] != adreq_s[1];

  ad9866_spi u_adspi (
    .clk   (pi_rx_clk),
    .start (ad_start),
    .rw    (ad_cmd[15]),
    .addr  (ad_cmd[12:8]),
    .wdata (ad_cmd[7:0]),
    .busy  (ad_busy),
    .rdata (ad_rdata),
    .sen_n (rffe_ad9866_sen_n),
    .sclk  (rffe_ad9866_sclk),
    .sdio  (rffe_ad9866_sdio),
    .sdo   (rffe_ad9866_sdo)
  );

  // --- Pennentest en heartbeats ---------------------------------------------
  // Normaal: alleen de heartbeats sturen (BCM23 en BCM16), de rest is ingang.
  // In pennentest-modus (CTRL bit 0) bepalen PIN_DIR en PIN_IO alles.
  wire         pintest = ctrl[CTRL_PINTEST];
  logic [31:0] drv_oe, drv_val;

  always_comb begin
    drv_oe  = 32'd0;
    drv_val = 32'd0;
    if (pintest) begin
      drv_oe  = pin_dir;
      drv_val = pin_out;
    end else begin
      drv_oe[23]  = 1'b1;  drv_val[23] = hb_pi;
      drv_oe[16]  = 1'b1;  drv_val[16] = hb_ad;
    end
  end

  assign pi_i2c_sda    = drv_oe[2]  ? drv_val[2]  : 1'bz;
  assign pi_i2c_scl    = drv_oe[3]  ? drv_val[3]  : 1'bz;
  assign pi_tx_data    = drv_oe[5]  ? drv_val[5]  : 1'bz;
  assign pi_tx_ready   = drv_oe[12] ? drv_val[12] : 1'bz;
  assign pi_cwr        = drv_oe[13] ? drv_val[13] : 1'bz;
  assign pi_spare1     = drv_oe[16] ? drv_val[16] : 1'bz;
  assign pi_cwl        = drv_oe[17] ? drv_val[17] : 1'bz;
  assign pi_rx_data[0] = drv_oe[18] ? drv_val[18] : 1'bz;
  assign pi_rx_data[1] = drv_oe[19] ? drv_val[19] : 1'bz;
  assign pi_rx_data[2] = drv_oe[20] ? drv_val[20] : 1'bz;
  assign pi_rx_data[3] = drv_oe[21] ? drv_val[21] : 1'bz;
  assign pi_spare0     = drv_oe[23] ? drv_val[23] : 1'bz;
  assign pi_rx_samples = drv_oe[25] ? drv_val[25] : 1'bz;

  always_comb begin
    pin_in     = 32'd0;
    pin_in[2]  = pi_i2c_sda;
    pin_in[3]  = pi_i2c_scl;
    pin_in[4]  = pi_tx_clk;
    pin_in[5]  = pi_tx_data;
    pin_in[12] = pi_tx_ready;
    pin_in[13] = pi_cwr;
    pin_in[16] = pi_spare1;
    pin_in[17] = pi_cwl;
    pin_in[18] = pi_rx_data[0];
    pin_in[19] = pi_rx_data[1];
    pin_in[20] = pi_rx_data[2];
    pin_in[21] = pi_rx_data[3];
    pin_in[23] = pi_spare0;
    pin_in[25] = pi_rx_samples;
  end

endmodule
