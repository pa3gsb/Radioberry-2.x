// radioberry-diag: SPI-master naar de AD9866, met read-back via SDO.
//
// Draait op de Pi-klok (10 MHz); SCLK naar de AD9866 is de helft (5 MHz,
// datasheet: max. 32 MHz). Eén transactie = 16 bits, MSB eerst:
//   bit 15     R/W (1 = lezen)
//   bit 14..13 N1 N0 = 00 (één byte)
//   bit 12..8  adres A4..A0
//   bit  7..0  data
// SCLK rust laag; de AD9866 leest SDIO op de stijgende flank en zet bij lezen
// de data op de dalende flank op SDO (alleen in 4-wire modus, reg 0x00 bit 7).
// De master leest SDO terwijl SCLK hoog is, net als ad9866ctrl.v in Hermes-Lite2.

module ad9866_spi (
  input  logic       clk,
  input  logic       start,      // puls van één klok
  input  logic       rw,         // 1 = lezen
  input  logic [4:0] addr,
  input  logic [7:0] wdata,
  output logic       busy,
  output logic [7:0] rdata,

  output logic       sen_n,
  output logic       sclk,
  output logic       sdio,
  input  logic       sdo
);

  logic [15:0] sr    = 16'd0;
  logic [4:0]  nbits = 5'd0;
  logic        run   = 1'b0;

  initial begin
    sen_n = 1'b1;
    sclk  = 1'b0;
    rdata = 8'd0;
  end

  always_ff @(posedge clk) begin
    if (!run) begin
      sclk  <= 1'b0;
      sen_n <= 1'b1;
      if (start) begin
        sr    <= {rw, 2'b00, addr, rw ? 8'h00 : wdata};
        nbits <= 5'd16;
        sen_n <= 1'b0;
        run   <= 1'b1;
      end
    end else if (!sclk) begin
      sclk <= 1'b1;                       // AD9866 samplet SDIO
    end else begin
      sclk  <= 1'b0;                      // AD9866 zet volgende SDO-bit
      sr    <= {sr[14:0], sdo};
      nbits <= nbits - 5'd1;
      if (nbits == 5'd1) begin
        run   <= 1'b0;
        rdata <= {sr[6:0], sdo};
      end
    end
  end

  assign sdio = sr[15];
  assign busy = run;

endmodule
