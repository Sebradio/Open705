// Counts the rising edges of a signal, clocked by the signal itself, so it
// needs no clock of its own.
//
// half: the signal halved. One flip-flop toggles as fast as a pin can
//       (250 MHz); a 32-bit counter in the slow corner manages only about
//       180 MHz, so it counts half's edges: the signal's edges are about
//       twice the count.
// gray: the count in Gray code, one count behind. Only one bit changes at a
//       time, so a reader in another clock domain that samples it during a
//       change is off by at most one count.
// The initial values are the power-up values, set at configuration.
`default_nettype none

module edge_counter (
    input  logic        sig,
    output logic [31:0] gray = '0
);
    logic        half  = 1'b0;
    logic [31:0] count = '0;

    always_ff @(posedge sig)
        half <= ~half;

    always_ff @(posedge half) begin
        count <= count + 1'b1;
        gray  <= count ^ (count >> 1);
    end
endmodule

`default_nettype wire
