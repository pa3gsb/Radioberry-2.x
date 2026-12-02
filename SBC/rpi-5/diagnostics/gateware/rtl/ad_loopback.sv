// radioberry-diag: test van de 6-bits databus tussen FPGA en AD9866.
//
// Met de digitale loopback van de AD9866 (reg 0x0D bit 6) komt de TX-data
// rechtstreeks terug op de RX-poort. Dit blok stuurt 12-bit woorden als twee
// nibbles over TX[5:0] en leest RX[5:0] terug, met exact dezelfde timing als
// ad9866.v in Hermes-Lite2 (full-duplex, SLOW_LNA), op clk_2x (153,6 MHz):
//   TX: hoge nibble met TXSYNC = 0, daarna lage nibble met TXSYNC = 1
//   RX: woord = {nibble vóór RXSYNC, nibble mét RXSYNC}
//
// Modi (mode):
//   0 uit: TX-bus 0, TXSYNC 0, checker staat stil
//   1 vast woord 'pat'                  -> fout als rx != pat
//   2 afwisselend 'pat' en ~pat         -> fout als rx niet ~vorige of niet pat/~pat
//   3 teller (+1 per woord)             -> fout als rx != vorige + 1
//   4 sinus uit een NCO (voor de TX-toon, laag 8); de checker doet dan niets
// De checker telt woorden en fouten en ORt de foutbits, zolang 'enable' hoog is.
// rbtest zet enable laag voordat het de tellers leest (dan staan ze stil).

module ad_loopback (
  input  logic        clk_2x,
  input  logic [2:0]  mode,        // statisch (SPI-domein)
  input  logic [31:0] nco_inc,     // fase-stap per woord (76,8 Mwoord/s), statisch
  input  logic [11:0] nco_amp,     // amplitude 0..2047, statisch
  input  logic [11:0] pat,         // statisch (SPI-domein)
  input  logic        enable,      // uit het SPI-domein, wordt gesynchroniseerd
  input  logic        clr_toggle,  // elke wissel = statistiek wissen

  output logic [5:0]  ad_tx,
  output logic        ad_txsync,
  input  logic [5:0]  ad_rx,
  input  logic        ad_rxsync,

  output logic [31:0] words,
  output logic [31:0] errors,
  output logic [11:0] errbits,
  output logic [11:0] last,

  output logic [11:0] rx_word_o,   // voor de RX-opname
  output logic        rx_valid_o
);

  // --- Synchronisatie van de besturing -------------------------------------
  logic [2:0] mode_s1, mode_s2;
  logic [2:0] en_s  = 3'b000;
  logic [2:0] clr_s = 3'b000;

  always_ff @(posedge clk_2x) begin
    mode_s1 <= mode;  mode_s2 <= mode_s1;
    en_s    <= {en_s[1:0], enable};
    clr_s   <= {clr_s[1:0], clr_toggle};
  end

  logic        tx_sync = 1'b0;              // hoog = tweede nibble van een woord

  // --- NCO voor de TX-toon ----------------------------------------------------
  logic [11:0] sine_rom [0:1023];
  initial $readmemh("../../rtl/sine1024.hex", sine_rom);

  logic [31:0] phase = 32'd0;
  logic signed [11:0] sin_v = 12'sd0;
  logic signed [23:0] prod  = 24'sd0;
  logic [11:0] nco_out = 12'd0;

  always_ff @(posedge clk_2x) begin
    if (tx_sync)                              // één stap per woord
      phase <= phase + nco_inc;
    sin_v   <= sine_rom[phase[31:22]];
    prod    <= sin_v * $signed({1'b0, nco_amp[10:0]});
    nco_out <= prod[22:11];
  end

  // --- Zender (zoals ad9866.v) ----------------------------------------------
  logic [11:0] tx_word = 12'd0, tx_d1 = 12'd0;
  logic        alt     = 1'b0;

  always_ff @(posedge clk_2x) begin
    tx_sync <= ~tx_sync;
    if (mode_s2 == 3'd0) begin
      ad_tx     <= 6'h00;
      ad_txsync <= 1'b0;
    end else begin
      if (tx_sync) begin
        // nieuw woord kiezen
        case (mode_s2)
          3'd1: tx_word <= pat;
          3'd2: begin alt <= ~alt; tx_word <= alt ? ~pat : pat; end
          3'd4: tx_word <= nco_out;
          default: tx_word <= tx_word + 12'd1;
        endcase
        tx_d1 <= tx_word;
        ad_tx <= tx_d1[5:0];
      end else begin
        ad_tx <= tx_d1[11:6];
      end
      ad_txsync <= tx_sync;
    end
  end

  // --- Ontvanger (zoals ad9866.v) -------------------------------------------
  logic [5:0]  rx_d1, rx_d2;
  logic        rxsync_d1;
  logic [11:0] rx_word;
  logic        rx_valid = 1'b0;

  always_ff @(posedge clk_2x) begin
    rx_d1     <= ad_rx;
    rx_d2     <= rx_d1;
    rxsync_d1 <= ad_rxsync;
    rx_valid  <= 1'b0;
    if (rxsync_d1) begin
      rx_word  <= {rx_d2, rx_d1};
      rx_valid <= 1'b1;
    end
  end

  assign rx_word_o  = rx_word;
  assign rx_valid_o = rx_valid;

  // --- Checker ------------------------------------------------------------
  logic [11:0] prev   = 12'd0;
  logic        primed = 1'b0;
  logic [11:0] expect_w;
  logic        bad;

  always_comb begin
    case (mode_s2)
      3'd1:    expect_w = pat;
      3'd2:    expect_w = ~prev;
      default: expect_w = prev + 12'd1;
    endcase
    bad = (rx_word != expect_w);
    if (mode_s2 == 3'd2 && rx_word != pat && rx_word != ~pat)
      bad = 1'b1;
  end

  initial begin
    words   = 32'd0;
    errors  = 32'd0;
    errbits = 12'd0;
    last    = 12'd0;
  end

  always_ff @(posedge clk_2x) begin
    if (clr_s[2] != clr_s[1]) begin
      words   <= 32'd0;
      errors  <= 32'd0;
      errbits <= 12'd0;
      primed  <= 1'b0;
    end else if (rx_valid && en_s[2] && mode_s2 != 3'd0 && mode_s2 != 3'd4) begin
      prev   <= rx_word;
      last   <= rx_word;
      primed <= 1'b1;
      if (primed) begin
        words <= words + 32'd1;
        if (bad) begin
          errors  <= errors + 32'd1;
          errbits <= errbits | (rx_word ^ expect_w);
        end
      end
    end else if (rx_valid) begin
      last <= rx_word;
    end
  end

endmodule
