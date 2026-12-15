// One serial data line from a SHARC SPORT, the mirror of sport_out.sv:
// the transmit IF the SHARC sends on SPORT2A (DFX_TXIF), in the format
// our SHARC program sets its transmitters to (src/dsp/board.c, 32-bit
// I2S, our BCLK and FRM): two 32-bit slots a frame, MSB first, one BCLK
// after FRM changes, slot 0 while FRM is low, slot 1 while it is high.
// The SHARC changes the line as BCLK falls; it is taken as BCLK rises.
//
// count is audio_clocks.sv's: BCLK is count[1], FRM is ~count[7]. The
// line goes through one flip-flop first (it comes from the SHARC's clock
// domain), then a bit is taken at count[1:0] = 10, where BCLK has just
// risen in the delayed copy. With the one-bit delay the 64 bits of a
// frame are BCLKs 1 .. 32 (slot 1, FRM high: count 0 .. 127) and 33 ..
// 64 (slot 0; the 64th is BCLK 0 of the next frame). So when BCLK 0's bit
// is in, at count 3, the register holds slot 1 then slot 0: both are
// taken there, and got pulses for one clock.
`default_nettype none

module sport_in (
    input  logic        clk,            // MCLK
    input  logic [7:0]  count,          // audio_clocks.sv's
    input  logic        sd,             // the data line
    output logic [31:0] slot0 = '0,
    output logic [31:0] slot1 = '0,
    output logic        got = 1'b0
);
    logic        sd1 = 1'b0;
    logic [63:0] sr = '0;

    always_ff @(posedge clk) begin
        sd1 <= sd;
        got <= 1'b0;
        if (count[1:0] == 2'b10)
            sr <= {sr[62:0], sd1};
        if (count == 8'd3) begin
            slot1 <= sr[63:32];
            slot0 <= sr[31:0];
            got   <= 1'b1;
        end
    end
endmodule

`default_nettype wire
