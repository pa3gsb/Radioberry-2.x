// radioberry-diag: SPI-slave met registerbank.
//
// Loopt volledig op SCLK van de Pi: er is geen andere klok nodig. Daarmee werkt
// laag 2 zodra de FPGA geladen is, ook als de 76,8 MHz of de Pi-GPCLK ontbreekt.
//
// SPI-mode 3 (CPOL=1, CPHA=1), net als de radioberry-driver:
//   - de Pi zet MOSI op de dalende flank, de FPGA samplet op de stijgende;
//   - de FPGA zet MISO op de dalende flank, de Pi samplet op de stijgende.
//
// Frame (40 bits, MSB eerst), CE0 of CE1 laag:
//   bit 39..32  commando: bit 7 = 1 lezen / 0 schrijven, bit 6..0 = adres
//   bit 31..0   data (schrijven: van de Pi; lezen: van de FPGA)
//
// Signalen uit andere klokdomeinen (clkstat, pin_in) gaan door een
// synchronizer van twee trappen op SCLK. Na de 8 commandobits van een frame zijn
// die gevuld met verse waarden; pas dan wordt de leesdata geladen.

module spi_regs
  import rbdiag_pkg::*;
#(
  parameter logic IS_CL025 = 1'b0
) (
  input  logic        sck,
  input  logic        mosi,
  input  logic        ce0_n,
  input  logic        ce1_n,
  output logic        miso,
  output logic        miso_oe,

  input  logic [31:0] clkstat_async,   // gray-tellers van de klokmonitors
  input  logic [31:0] pin_in_async,    // niveaus van de Pi-lijnen (per BCM)
  input  logic [4:0][31:0] cnt_async, // tellerstanden (stabiel na een meting)
  input  logic        meas_done_tgl,   // wisselt als een meting klaar is
  input  logic        pll_locked,
  input  logic        ad_busy_async,
  input  logic        ad_done_tgl,     // wisselt als een AD9866-transactie klaar is
  input  logic [7:0]  ad_rdata_async,
  input  logic [31:0] lb_words_async,  // databustest (stabiel als de checker uit staat)
  input  logic [31:0] lb_errs_async,
  input  logic [11:0] lb_bits_async,
  input  logic [11:0] lb_last_async,
  input  logic        cap_done_tgl,
  input  logic [23:0] cap_rdata,       // RAM-uitgang, geklokt op SCLK
  input  logic [7:0]  io_in_async,

  output logic [31:0] ctrl,
  output logic [31:0] pin_dir,
  output logic [31:0] pin_out,
  output logic [31:0] gate_len,
  output logic        meas_req_tgl,
  output logic [15:0] ad_cmd,
  output logic        ad_req_tgl,
  output logic [2:0]  ad_pins,
  output logic [31:0] lb_ctrl,
  output logic [11:0] lb_pat,
  output logic        lb_clr_tgl,
  output logic        cap_req_tgl,
  output logic [12:0] cap_raddr,
  output logic [31:0] nco_inc,
  output logic [11:0] nco_amp,
  output logic [3:0]  io_out
);

  wire cs_n = ce0_n & ce1_n;

  logic [5:0]  bitcnt;        // aantal gesamplede bits in dit frame (0..40)
  logic [7:0]  cmd;
  logic [30:0] rx_sr;         // laatste 31 databits; bit 0 komt direct uit mosi
  logic [31:0] tx_sr;
  logic [31:0] scratch     = 32'h0000_0000;
  logic [1:0]  ce_at_start = 2'b11;
  logic [31:0] ctrl_r      = 32'h0000_0000;
  logic [31:0] pin_dir_r   = 32'h0000_0000;
  logic [31:0] pin_out_r   = 32'h0000_0000;
  logic [31:0] gate_r      = 32'd10_000_000;
  logic        meas_req_r  = 1'b0;
  logic [15:0] ad_cmd_r    = 16'h0000;
  logic        ad_req_r    = 1'b0;
  logic [2:0]  ad_pins_r   = 3'b011;     // TXQUIET_n laag: TX stil
  logic [31:0] lb_ctrl_r   = 32'd0;
  logic [11:0] lb_pat_r    = 12'd0;
  logic        lb_clr_r    = 1'b0;
  logic        cap_req_r   = 1'b0;
  logic [12:0] cap_addr_r  = 13'd0;
  logic [31:0] nco_inc_r   = 32'd0;
  logic [11:0] nco_amp_r   = 12'd0;
  logic [3:0]  io_out_r    = 4'd0;      // alle uitgangen inactief
  logic [7:0]  ioin_s1, ioin_s2;
  logic [1:0]  capdone_s;
  logic [31:0] rdata;

  logic [31:0] clkstat_s1, clkstat_s2;
  logic [31:0] pin_in_s1,  pin_in_s2;
  logic [1:0]  done_s, addone_s, lock_s, adbusy_s;

  wire       is_read = cmd[7];
  wire [6:0] addr    = cmd[6:0];
  wire [31:0] wdata  = {rx_sr, mosi};

  // --- Synchronizers -------------------------------------------------------
  always_ff @(posedge sck) begin
    clkstat_s1 <= clkstat_async;  clkstat_s2 <= clkstat_s1;
    pin_in_s1  <= pin_in_async;   pin_in_s2  <= pin_in_s1;
    done_s     <= {done_s[0], meas_done_tgl};
    addone_s   <= {addone_s[0], ad_done_tgl};
    lock_s     <= {lock_s[0], pll_locked};
    adbusy_s   <= {adbusy_s[0], ad_busy_async};
    capdone_s  <= {capdone_s[0], cap_done_tgl};
    ioin_s1    <= io_in_async;    ioin_s2    <= ioin_s1;
  end

  // --- Ontvangen (stijgende flank) ---------------------------------------
  always_ff @(posedge sck or posedge cs_n) begin
    if (cs_n) begin
      bitcnt <= 6'd0;
    end else begin
      if (bitcnt != 6'd40)
        bitcnt <= bitcnt + 6'd1;
      if (bitcnt < 6'd8)
        cmd <= {cmd[6:0], mosi};
      else
        rx_sr <= {rx_sr[29:0], mosi};
    end
  end

  // Registers die een frame overleven: geen reset op CS.
  always_ff @(posedge sck) begin
    if (!cs_n && bitcnt == 6'd0)
      ce_at_start <= {ce1_n, ce0_n};

    if (!cs_n && bitcnt == 6'd39 && !is_read) begin
      case (addr)
        A_SCRATCH: scratch   <= wdata;
        A_CTRL:    ctrl_r    <= wdata;
        A_PIN_DIR: pin_dir_r <= wdata & PIN_OUTMASK;
        A_PIN_IO:  pin_out_r <= wdata & PIN_OUTMASK;
        A_GATE:    gate_r    <= wdata;
        A_MEASURE: meas_req_r <= ~meas_req_r;
        A_AD_CMD:  begin ad_cmd_r <= wdata[15:0]; ad_req_r <= ~ad_req_r; end
        A_AD_PINS: ad_pins_r <= wdata[2:0];
        A_LB_CTRL: lb_ctrl_r <= wdata;
        A_LB_PAT:  lb_pat_r  <= wdata[11:0];
        A_LB_CLR:  lb_clr_r  <= ~lb_clr_r;
        A_CAP_CTRL: cap_req_r <= ~cap_req_r;
        A_CAP_ADDR: cap_addr_r <= wdata[12:0];
        A_TX_NCO:  nco_inc_r <= wdata;
        A_TX_AMP:  nco_amp_r <= wdata[11:0];
        A_IO_OUT:  io_out_r  <= wdata[3:0];
        default: ;
      endcase
    end
    // Na het lezen van CAP_DATA schuift de leespositie op.
    if (!cs_n && bitcnt == 6'd39 && is_read && addr == A_CAP_DATA)
      cap_addr_r <= cap_addr_r + 13'd1;
  end

  assign ctrl    = ctrl_r;
  assign pin_dir = pin_dir_r;
  assign pin_out = pin_out_r;
  assign gate_len     = gate_r;
  assign meas_req_tgl = meas_req_r;
  assign ad_cmd       = ad_cmd_r;
  assign ad_req_tgl   = ad_req_r;
  assign ad_pins      = ad_pins_r;
  assign lb_ctrl      = lb_ctrl_r;
  assign lb_pat       = lb_pat_r;
  assign lb_clr_tgl   = lb_clr_r;
  assign cap_req_tgl  = cap_req_r;
  assign cap_raddr    = cap_addr_r;
  assign nco_inc      = nco_inc_r;
  assign nco_amp      = nco_amp_r;
  assign io_out       = io_out_r;

  // Klaar = het verzoek en het antwoord staan weer gelijk.
  wire meas_busy = (meas_req_r != done_s[1]);
  wire ad_wait   = (ad_req_r != addone_s[1]) | adbusy_s[1];

  // --- Leesmultiplexer ----------------------------------------------------
  always_comb begin
    case (addr)
      A_ID:      rdata = RB_MAGIC;
      A_VERSION: rdata = {IS_CL025, 15'd0, VER_MAJOR, VER_MINOR};
      A_SCRATCH: rdata = scratch;
      A_CLKSTAT: rdata = clkstat_s2;
      A_CTRL:    rdata = ctrl_r;
      A_CESTAT:  rdata = {30'd0, ce_at_start};
      A_PIN_DIR: rdata = pin_dir_r;
      A_GATE:    rdata = gate_r;
      A_MEASURE: rdata = {23'd0, lock_s[1], 7'd0, ~meas_busy};
      A_CNT53:   rdata = cnt_async[0];
      A_CNT69:   rdata = cnt_async[1];
      A_CNT71:   rdata = cnt_async[2];
      A_CNTPLL0: rdata = cnt_async[3];
      A_CNTPLL1: rdata = cnt_async[4];
      A_AD_CMD:  rdata = {16'd0, ad_cmd_r};
      A_AD_RES:  rdata = {ad_wait, 23'd0, ad_rdata_async};
      A_AD_PINS: rdata = {29'd0, ad_pins_r};
      A_LB_CTRL: rdata = lb_ctrl_r;
      A_LB_PAT:  rdata = {20'd0, lb_pat_r};
      A_LB_WORDS:rdata = lb_words_async;
      A_LB_ERRS: rdata = lb_errs_async;
      A_LB_BITS: rdata = {4'd0, lb_last_async, 4'd0, lb_bits_async};
      A_CAP_CTRL:rdata = {31'd0, cap_req_r == capdone_s[1]};
      A_CAP_ADDR:rdata = {19'd0, cap_addr_r};
      A_CAP_DATA:rdata = {4'd0, cap_rdata[23:12], 4'd0, cap_rdata[11:0]};
      A_TX_NCO:  rdata = nco_inc_r;
      A_TX_AMP:  rdata = {20'd0, nco_amp_r};
      A_IO_OUT:  rdata = {28'd0, io_out_r};
      A_IO_IN:   rdata = {24'd0, ioin_s2};
      A_PIN_IO:  rdata = pin_in_s2 & PIN_MASK;
      default:   rdata = 32'h0000_0000;
    endcase
  end

  // --- Zenden (dalende flank) ---------------------------------------------
  // Na 8 gesamplede bits is het commando compleet; op de dalende flank die
  // daarop volgt komt databit 31 op MISO, vóór de stijgende flank waarop de Pi
  // hem leest.
  always_ff @(negedge sck or posedge cs_n) begin
    if (cs_n)
      tx_sr <= 32'd0;
    else if (bitcnt == 6'd8)
      tx_sr <= is_read ? rdata : 32'd0;
    else
      tx_sr <= {tx_sr[30:0], 1'b0};
  end

  assign miso    = tx_sr[31];
  assign miso_oe = ~cs_n;

endmodule
