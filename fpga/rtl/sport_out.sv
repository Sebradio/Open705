// One serial data line to a SHARC SPORT, in the format our SHARC program
// sets its receivers to (src/dsp/board.c: "32-bit I2S, external clock and
// frame"; stock's formats, docs/ic705/DSP.md):
// - BCLK and FRM from audio_clocks.sv; two 32-bit slots a frame.
// - Slot 0 while FRM is low, slot 1 while it is high (I2S: left on low).
// - MSB first, one BCLK after FRM changes (I2S's one-bit delay).
// - The bit changes as BCLK falls; the SHARC takes it as BCLK rises.
//
// count is audio_clocks.sv's: BCLK is count[1], FRM is ~count[7]. Bit
// m = count[7:2] of the 64 BCLKs counts from FRM rising. With the one-bit
// delay, the bit sent during BCLK m + 1 is
//   slot (m < 32 ? 1 : 0), bit 31 - m[4:0], that is ~count[6:2],
// and it is set at the last MCLK of BCLK m (count[1:0] = 11), which is
// where BCLK falls.
//
// A frame (FRM low, then high) runs from count 128 to count 127. The
// caller changes slot0 and slot1 at the MCLK edge where count is 127: the
// same edge sets the last bit of slot 1 from the old words, and the new
// ones then stand for the whole next frame.
`default_nettype none

module sport_out (
    input  logic        clk,            // MCLK
    input  logic [7:0]  count,          // audio_clocks.sv's
    input  logic [31:0] slot0,
    input  logic [31:0] slot1,
    output logic        sd = 1'b0       // the data line
);
    always_ff @(posedge clk)
        if (count[1:0] == 2'b11)
            sd <= count[7] ? slot0[~count[6:2]] : slot1[~count[6:2]];
endmodule

`default_nettype wire
