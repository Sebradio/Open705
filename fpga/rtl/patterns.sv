// Step 5 of docs/fpga/PLAN.md: test patterns to the SHARC. Everything of
// step 4 (boot.sv: the clocks, the SHARC's boot switch), and known words
// on the three data lines to the SHARC's SPORTs (sport_out.sv's format):
//
//   DFR_RXIF  SPORT4A, the main receiver's IQ in stock:
//             slot 0 the frame count, slot 1 our ID 4C5305 (top 24 bits:
//             the ARM's "scope raw" sees those, not the low byte)
//   DFR_WFM   SPORT4B, stock's wide-FM audio: slot 0 a 1 kHz sine at a
//             quarter of full scale, slot 1 zero. Our SHARC program plays
//             slot 0 on the speaker in WFM: a tone.
//   DFR_SCIF  SPORT3A, stock's band scope: slot 0 the frame count, slot 1
//             its complement
//
// The frame count is 24 bits in the top of the word, one a frame (48 kHz).
`default_nettype none

module patterns (
    // The clocks (step 3)
    input  logic X_T9,      // T9:  the TCXO's 64.512 MHz
    output logic MCLK,      // A2:  12.288 MHz, also the SHARC's CLKIN
    output logic BCLK,      // B3:  3.072 MHz
    output logic FRM,       // A3:  48 kHz

    // The ARM's RSPI3 and the image flash's bus, for the SHARC's boot
    // switch (step 4, boot.sv has them explained)
    input  logic DSPCK,     // A5:  ARM P3_0
    input  logic DSPCS,     // A4:  ARM P3_1
    input  logic DSPR,      // B5:  ARM P3_2
    input  logic RBT_CK,    // A10: the flash's clock
    input  logic RBT_CS,    // B10: the flash's select
    input  logic RBT_DI,    // A11: the flash's output
    output logic RBT_CK_IF, // B4:  SHARC SPICLK, while booting
    output logic RBT_CS_IF, // B7:  SHARC SPI_DS, while booting
    output logic RBT_DO_IF, // D9:  SHARC MOSI, while booting

    // The data lines to the SHARC's SPORTs, 22 ohm each (pins.csv)
    output logic DFR_RXIF,  // D1:  SPORT4A
    output logic DFR_WFM,   // C2:  SPORT4B
    output logic DFR_SCIF   // G2:  SPORT3A
);
    logic [7:0]  count;     // MCLKs into audio_clocks.sv's frame, 0..255:
                            // every SPORT line is set by it, in step with
                            // BCLK and FRM
    logic        on;        // the boot switch: 1 between 02000090 and 020000A0

    // The frame count: one up a frame (48 000 a second), from 0 when the
    // FPGA is configured; it wraps after 2^24 frames, about 5.8 minutes.
    // Each frame different and foreseeable: a lost frame, a slot out of
    // place or a bit order wrong shows at once in what the ARM reads.
    logic [23:0] frame = '0;
    logic [5:0]  step = '0; // the sine's sample, 0..47: 48 frames a period,
                            // 48 kHz / 48 = 1 kHz
    logic [23:0] sine;      // sine_1k.sv's value for step

    pll_mclk pll (.tcxo(X_T9), .mclk(MCLK));
    audio_clocks div (.clk(MCLK), .bclk(BCLK), .frm(FRM), .count);

    // the boot switch, as boot.sv
    sharc_boot sw (.DSPCK, .DSPCS, .DSPR, .on);
    assign RBT_CK_IF = on ? RBT_CK : 1'bz;
    assign RBT_CS_IF = on ? RBT_CS : 1'bz;
    assign RBT_DO_IF = on ? RBT_DI : 1'bz;

    // The next frame's words, at count 127: the same MCLK edge sends the
    // last bit of this frame's (sport_out.sv), so a word never changes in
    // the middle of going out.
    always_ff @(posedge MCLK)
        if (count == 8'd127) begin
            frame <= frame + 1'b1;
            step  <= step == 6'd47 ? 6'd0 : step + 1'b1;
        end

    // A lookup table, no clock: sine follows step at once.
    sine_1k sin (.step, .s(sine));

    // Three copies of the same serializer, one a line, all on count. Each
    // slot is 32 bits: 24 of data at the top (stock's format, left-
    // justified; the ARM's "scope raw" does not see the low byte), and
    // 8'h00 below. In one frame, for instance (frame 0E7A36, step 4):
    //   DFR_RXIF  0E7A3600  4C530500
    //   DFR_WFM   10000000  00000000
    //   DFR_SCIF  0E7A3600  F185C900
    //
    // DFR_RXIF, SPORT4A (stock: the main receiver's IQ): slot 0 the frame
    // count, slot 1 a constant, our ID: 4C 53 is "LS" (as listen.sv's
    // 4C530002), 05 step 5. The ARM reads it through the SHARC ("scope ssif
    // 5", "scope raw"): change it with each version.
    sport_out rxif (.clk(MCLK), .count, .sd(DFR_RXIF),
                    .slot0({frame, 8'h00}), .slot1(32'h4C53_0500));
    // DFR_WFM, SPORT4B (stock: the wide-FM audio): slot 0 the 1 kHz sine,
    // slot 1 zero. Our SHARC program plays slot 0 on the speaker in WFM.
    sport_out wfm  (.clk(MCLK), .count, .sd(DFR_WFM),
                    .slot0({sine, 8'h00}), .slot1(32'h0));
    // DFR_SCIF, SPORT3A (stock: the band scope's samples): slot 0 the frame
    // count, slot 1 its complement (~, every bit flipped). The two add up
    // to FFFFFF in the top 24 bits: slots swapped or shifted show at once.
    sport_out scif (.clk(MCLK), .count, .sd(DFR_SCIF),
                    .slot0({frame, 8'h00}), .slot1({~frame, 8'h00}));
endmodule

`default_nettype wire
