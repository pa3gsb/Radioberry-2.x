// radioberry-diag: frequentietellers met een gate op de Pi-klok.
//
// gate_gen (Pi-klokdomein): na een startverzoek is 'gate' precies GATE
// Pi-klokperioden hoog. Met GATE = 10 000 000 en 10 MHz is dat 1 s.
// edge_count (per gemeten klok): telt zolang de (gesynchroniseerde) gate hoog
// is en houdt de stand daarna vast. De synchronisatie kost aan begin en eind
// evenveel klokken, dus de fout is hooguit ±1 telling.

module gate_gen (
  input  logic        clk,          // Pi-klok
  input  logic        req_toggle,   // uit het SPI-domein: elke wissel = start
  input  logic [31:0] gate_len,     // statisch tijdens een meting
  output logic        gate,
  output logic        done_toggle   // wisselt als de meting klaar is
);

  logic [2:0]  req_s = 3'b000;
  logic [31:0] cnt   = 32'd0;
  logic [4:0]  tail  = 5'd0;

  initial begin
    gate        = 1'b0;
    done_toggle = 1'b0;
  end

  always_ff @(posedge clk) begin
    req_s <= {req_s[1:0], req_toggle};

    if (req_s[2] != req_s[1] && !gate && tail == 0) begin
      gate <= 1'b1;
      cnt  <= gate_len;
    end else if (gate) begin
      if (cnt <= 32'd1) begin
        gate <= 1'b0;
        tail <= 5'd31;              // tellers de tijd geven om te stoppen
      end
      cnt <= cnt - 32'd1;
    end else if (tail != 0) begin
      tail <= tail - 5'd1;
      if (tail == 5'd1)
        done_toggle <= ~done_toggle;
    end
  end

endmodule


module edge_count (
  input  logic        clk,     // gemeten klok
  input  logic        gate,    // uit het Pi-klokdomein
  output logic [31:0] count
);

  logic [2:0] g = 3'b000;

  initial count = 32'd0;

  always_ff @(posedge clk) begin
    g <= {g[1:0], gate};
    if (g[1] && !g[2])
      count <= 32'd0;
    else if (g[1])
      count <= count + 32'd1;
  end

endmodule
