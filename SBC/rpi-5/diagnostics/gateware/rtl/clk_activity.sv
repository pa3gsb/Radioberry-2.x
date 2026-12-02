// radioberry-diag: activiteitsmonitor voor één klok.
//
// Een vrijlopende teller in het eigen klokdomein. De bovenste 8 bits gaan als
// gray-code naar buiten, zodat het SPI-domein ze veilig kan samplen: de Pi leest
// twee keer en ziet aan een verschil dat de klok loopt. Eén tellerbit dient als
// heartbeat (een langzame blokgolf naar een Pi-pin).

module clk_activity #(
  parameter int W  = 24,   // tellerbreedte
  parameter int HB = 19    // bit voor de heartbeat
) (
  input  logic       clk,
  output logic [7:0] gray,
  output logic       heartbeat
);

  logic [W-1:0] cnt = '0;
  logic [7:0]   g   = '0;

  always_ff @(posedge clk) begin
    cnt <= cnt + 1'b1;
    g   <= cnt[W-1:W-8] ^ (cnt[W-1:W-8] >> 1);
  end

  assign gray      = g;
  assign heartbeat = cnt[HB];

endmodule
