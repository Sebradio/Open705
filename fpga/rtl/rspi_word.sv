// The ARM's command words to the SHARC, as heard on RSPI3 (the FPGA sits on
// the same lines), in the ADC's clock: the band scope's settings come in
// our own words among them (scope_set.sv).
//
// RSPI3 is SPI mode 0, MSB first, about 2 MHz after boot (sharc_boot.sv);
// a word is four bytes, DSPCS rising after each, and the ARM keeps DSPCS
// high for 50 us after a word (src/drivers/dsp.c dsp_word()). So all three
// lines are taken through two flip-flops (about 31 clocks a bit), bits
// shift in as DSPCK rises while DSPCS is low, and DSPCS high for 512
// clocks (8 us; between a word's bytes it is about 0.5 us) starts the
// count of 32 again. got is high for one clock with each whole word.
`default_nettype none

module rspi_word (
    input  logic        clk,            // the ADC's, 64.512 MHz
    input  logic        DSPCK,
    input  logic        DSPCS,
    input  logic        DSPR,
    output logic [31:0] word = '0,
    output logic        got = 1'b0
);
    logic [2:0]  ck = '0;               // [1] in step, [2] a clock older
    logic [1:0]  cs = '1, dr = '0;
    logic [30:0] bits = '0;             // the word so far
    logic [4:0]  n = '0;                // its bits
    logic [9:0]  idle = '0;             // clocks with DSPCS high

    always_ff @(posedge clk) begin
        ck <= {ck[1:0], DSPCK};
        cs <= {cs[0], DSPCS};
        dr <= {dr[0], DSPR};
        got <= 1'b0;
        if (cs[1]) begin
            if (!idle[9])
                idle <= idle + 10'd1;
            else
                n <= '0;
        end else begin
            idle <= '0;
            if (ck[2:1] == 2'b01) begin
                bits <= {bits[29:0], dr[1]};
                n <= n + 5'd1;
                if (n == 5'd31) begin
                    word <= {bits, dr[1]};
                    got <= 1'b1;
                end
            end
        end
    end
endmodule

`default_nettype wire
