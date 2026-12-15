// Step 4 of docs/fpga/PLAN.md: the SHARC boots through our FPGA.
//
// - The audio clocks of step 3 (clocks.sv). MCLK is also the SHARC's
//   CLKIN: without it the SHARC does not run at all.
// - The boot switch (sharc_boot.sv). Between the boot words 02000090 and
//   020000A0 the image flash's bus is passed to the SHARC's boot SPI, so
//   the SHARC takes its program as the ARM clocks it out of the flash:
//     RBT_CK  (ARM's RSPI4 clock)  -> RBT_CK_IF  SHARC DPI_P03, SPICLK
//     RBT_CS  (the flash's select) -> RBT_CS_IF  SHARC DPI_P04, SPI_DS
//     RBT_DI  (the flash's output) -> RBT_DO_IF  SHARC DPI_P01, MOSI
//   (the SHARC's pins at reset: the HRM's "DPI Default Routing"; the nets
//   to them: manual p81). Otherwise these three are let go: the SHARC
//   drives them itself once it runs, to set up the ADC and the DAC.
//   RBT_DI_IF (DPI_P02) is the SHARC's MISO and is never driven here.
`default_nettype none

// The port names are pins.csv's nets (X_<ball>: a pin with no net name);
// build.py finds each one's ball and voltage there. "DI" and "DO" in the
// RBT_* names are the ARM's view: RBT_DI is data into the ARM, the flash's
// output. So the flash's RBT_DI goes to RBT_DO_IF, which is the SHARC's
// input (MOSI): the names cross, the wiring is right.
module boot (
    // The clocks (step 3)
    input  logic X_T9,      // T9:  the TCXO's 64.512 MHz, back from the DAC
                            //      block's clock buffers; the PLL's reference
    output logic MCLK,      // A2:  12.288 MHz to the SHARC's CLKIN, the C5517
                            //      and both codecs
    output logic BCLK,      // B3:  3.072 MHz bit clock: ARM P2_8, SHARC,
                            //      C5517, codecs
    output logic FRM,       // A3:  48 kHz frame: ARM P2_9, SHARC, C5517,
                            //      codecs

    // The ARM's RSPI3, which carries the boot words. The SHARC hears all
    // three lines too (its select is tied low), so it gets every word as
    // well; here only 02000090 and 020000A0 do anything.
    input  logic DSPCK,     // A5:  ARM P3_0, the clock (2.08 MHz, mode 0;
                            //      16.7 MHz in the SHARC's load, DSPCS
                            //      high then); also SHARC DPI_P05
    input  logic DSPCS,     // A4:  ARM P3_1, the FPGA's select, low active,
                            //      up again after every byte
    input  logic DSPR,      // B5:  ARM P3_2, the data, MSB first;
                            //      also SHARC DPI_P08

    // The image flash's bus (IC553): the ARM is its master (RSPI4, or GPIO
    // for images from the SD card)
    input  logic RBT_CK,    // A10: ARM P4_0, the flash's clock (also on H1,
                            //      DCLK, which configured the FPGA)
    input  logic RBT_CS,    // B10: ARM P4_1, the flash's select CE#
    input  logic RBT_DI,    // A11: the flash's output SO, ARM P4_3 (also on
                            //      H2, DATA0)

    // The SHARC's boot SPI, which it later uses as master for the ADC and
    // the DAC: driven only while the switch is on, high impedance otherwise
    output logic RBT_CK_IF, // B4:  SHARC DPI_P03, SPICLK
    output logic RBT_CS_IF, // B7:  SHARC DPI_P04, SPI_DS (slave select)
    output logic RBT_DO_IF  // D9:  SHARC DPI_P01, MOSI
);
    logic on;               // 1 between 02000090 and 020000A0

    clocks clk (.X_T9, .MCLK, .BCLK, .FRM);
    sharc_boot sw (.DSPCK, .DSPCS, .DSPR, .on);

    // the switch: the flash's lines to the SHARC while on, let go otherwise
    assign RBT_CK_IF = on ? RBT_CK : 1'bz;
    assign RBT_CS_IF = on ? RBT_CS : 1'bz;
    assign RBT_DO_IF = on ? RBT_DI : 1'bz;
endmodule

`default_nettype wire
