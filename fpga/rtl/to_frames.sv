// A frame's two slot words from the ADC's clock into SPORT frames (MCLK):
// the receiver's I and Q (hf_rx.sv), wide FM (wfm_rx.sv, rx_scope.sv).
//
// Both clocks come from the TCXO, so a 48 kHz frame is exactly 1344 ADC
// clocks: one new pair of words per frame. On the ADC's side each new pair
// goes into held, and flip changes. MCLK sees flip change through two
// flip-flops; by then held has stood still for two MCLKs at least, and
// stays so for the next 20 us: got takes it. At count 127 (the edge where
// sport_out.sv's words change) got goes into the slots.
`default_nettype none

module to_frames (
    input  logic               aclk,    // the ADC's
    input  logic               done,    // w0, w1 are new
    input  logic [31:0]        w0,
    input  logic [31:0]        w1,
    input  logic               clk,     // MCLK
    input  logic [7:0]         count,   // audio_clocks.sv's
    output logic [31:0]        slot0 = '0,
    output logic [31:0]        slot1 = '0
);
    logic [63:0] held = '0, got = '0;
    logic        flip = 1'b0;
    logic [2:0]  f = '0;

    always_ff @(posedge aclk)
        if (done) begin
            held <= {w0, w1};
            flip <= ~flip;
        end

    always_ff @(posedge clk) begin
        f <= {f[1:0], flip};
        if (f[2] != f[1])
            got <= held;
        if (count == 8'd127) begin
            slot0 <= got[63:32];
            slot1 <= got[31:0];
        end
    end
endmodule

`default_nettype wire
