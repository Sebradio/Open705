// The SHARC's boot switch (docs/ic705/DSP_BOOT.md, steps 4 and 5). The ARM
// sends boot words on RSPI3:
//   02000090  connect the image flash to the SHARC's boot SPI: on = 1
//   020000A0  the SHARC runs, its SPI is its own again:        on = 0
// RSPI3 is SPI mode 0, MSB first, and DSPCS selects the FPGA. The ARM sends
// a word as four bytes, and DSPCS may rise between them, so the last 32
// bits are kept across selects and checked each time DSPCS rises.
// The SHARC hears the same lines (its select is tied low): every word goes
// to it too, and only these two do anything here.
//
// Two clocks, and no synchronizer between them: word changes on DSPCK, on
// reads it when DSPCS rises. That is safe because the sender keeps them
// apart, not because of anything here:
// - RSPI3 itself (dsp.c: SPCMD0 = E70C, its top three bits): at least one
//   SPI clock, 480 ns at 2.08 MHz, between DSPCS falling and the first
//   DSPCK edge, between the last edge and DSPCS rising, and before the
//   next transfer. So word stands still for hundreds of ns around each
//   rising DSPCS; the paths inside take a few ns. boot.sdc makes all clocks
//   unrelated, so Quartus does not check this path: the margin is the
//   protocol's.
// - The firmware's order (dsp.c, DSP_BOOT.md step 4): 02000090 goes, then
//   1 ms, then the flash is read; 020000A0 only after RSPI4 is off. So on
//   never changes while the flash's lines are moving.
`default_nettype none

module sharc_boot (
    input  logic DSPCK,
    input  logic DSPCS,
    input  logic DSPR,
    output logic on = 1'b0
);
    logic [31:0] word = '0;             // the last 32 bits, newest in bit 0

    always_ff @(posedge DSPCK)
        if (!DSPCS)
            word <= {word[30:0], DSPR};

    always_ff @(posedge DSPCS)
        if (word == 32'h0200_0090)
            on <= 1'b1;
        else if (word == 32'h0200_00A0)
            on <= 1'b0;
endmodule

`default_nettype wire
