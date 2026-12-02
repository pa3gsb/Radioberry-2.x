// radioberry-diag: opname van ruwe RX-samples van de AD9866.
//
// Na een startverzoek worden 16384 opeenvolgende RX-woorden (12 bit, 76,8 Msps)
// in blok-RAM gezet, twee per adres (24 bit breed, 8192 adressen). De Pi leest
// ze daarna via SPI uit: de leespoort draait op SCLK, zodat er geen andere klok
// nodig is om de data op te halen.

module rx_capture (
  // schrijfkant (clk_2x)
  input  logic        clk_2x,
  input  logic [11:0] rx_word,
  input  logic        rx_valid,
  input  logic        start_toggle,   // uit het SPI-domein
  output logic        done_toggle,

  // leeskant (SPI-SCLK)
  input  logic        rclk,
  input  logic [12:0] raddr,
  output logic [23:0] rdata
);

  logic [23:0] mem [0:8191];

  logic [2:0]  st_s   = 3'b000;
  logic        active = 1'b0;
  logic        half   = 1'b0;
  logic [11:0] first  = 12'd0;
  logic [12:0] waddr  = 13'd0;
  logic        we     = 1'b0;
  logic [12:0] wa     = 13'd0;
  logic [23:0] wd     = 24'd0;

  initial done_toggle = 1'b0;

  always_ff @(posedge clk_2x) begin
    st_s <= {st_s[1:0], start_toggle};
    we   <= 1'b0;
    if (st_s[2] != st_s[1]) begin
      active <= 1'b1;
      half   <= 1'b0;
      waddr  <= 13'd0;
    end else if (active && rx_valid) begin
      if (!half) begin
        first <= rx_word;
        half  <= 1'b1;
      end else begin
        we    <= 1'b1;
        wa    <= waddr;
        wd    <= {rx_word, first};        // [11:0] = oudste sample
        half  <= 1'b0;
        waddr <= waddr + 13'd1;
        if (waddr == 13'd8191) begin
          active      <= 1'b0;
          done_toggle <= ~done_toggle;
        end
      end
    end
  end

  // Dual-clock RAM (wordt als M9K-blok-RAM herkend)
  always_ff @(posedge clk_2x)
    if (we)
      mem[wa] <= wd;

  always_ff @(posedge rclk)
    rdata <= mem[raddr];

endmodule
