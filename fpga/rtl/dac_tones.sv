// Step 12's first test (docs/fpga/PLAN.md): which of the twelve DAC
// lines is which bit. Line i gets a square wave of its own frequency,
// (444 + 3 i) x 15 750 Hz: 6.993, 7.040, ... 7.513 MHz. The DAC adds its
// bits with weights 1, 2, 4 ... 2048, so each tone comes out at its
// line's weight, 6 dB a bit apart; their order in a spectrum is the bit
// order.
//
// 15 750 Hz is 64.512 MHz / 4096, a bin of the ADC's snapshot
// (snapshot.sv): the tones sit on bin centres, so no window is needed.
// The phase steps are exact: (444 + 3 i) / 4096 of a turn = (444 + 3 i)
// << 20 in 32 bits. Each line is the top bit of its phase.
//
// Which lines toggle is set at run time by our word 1B on RSPI3
// (rspi_word.sv): 1B mmm lll, mmm the lines with a tone (bit i = line i),
// lll the level of the others. At power-up all twelve have their tones.
// Our word 1C iii 00s: s = 1 gives every line tone 3's frequency (7.135
// MHz, inside the 40 m transmit filter), iii the lines whose square wave
// is inverted. A line and an inverted one together give a tone of the
// difference of their weights: so the bits' order shows even where the
// transmitter's ALC flattens the bigger ones.
// Our word 1D ffffff: that common frequency, ffffff x 64.512 MHz / 2^24
// (3.845 Hz a step); at power-up tone 3's.
// Our word 1E aaaa: a sine at that frequency instead, amplitude aaaa of
// 32767 (0: the square waves again), from ddc_mix.sv's table, offset
// binary (the DAC's format: stock writes its register 2 as 0), its bits
// on the lines as found with the square waves (docs/fpga/PINS.md):
// lines 0..7 DB0..DB7, line 8 (N15) DB10, 9 (N16) DB11, 10 (P16) DB9,
// 11 (R16) DB8.
// Our word 1F 00000f: f = 1, the sine's frequency follows the sub-CPU's
// word (fp_freq.sv's step, as the receiver's NCO), not 1D.
`default_nettype none

module dac_tones (
    input  logic        clk,            // the TCXO's 64.512 MHz
    input  logic [31:0] word,           // rspi_word.sv's
    input  logic        got,
    input  logic [31:0] fp_inc,         // fp_freq.sv's step
    output logic [11:0] d               // line i: tone i, or its level
);
    logic [31:0] phase [12];
    logic [11:0] mask = '1, level = '0, inv = '0;
    logic        same = 1'b0;
    logic [31:0] common = '0;           // tone 3's phase, for "same"
    logic [23:0] step = 24'(453 << 12); // its step, from word 1D
    logic signed [15:0] amp = '0;       // word 1E
    logic signed [17:0] ci;             // amp x cos
    /* verilator lint_off UNUSEDSIGNAL */
    logic signed [17:0] cq;             // amp x sin: not used
    /* verilator lint_on UNUSEDSIGNAL */
    logic [11:0]        code;           // the sine, offset binary
    logic               follow = 1'b0;  // word 1F

    ddc_mix sine (.clk, .inc(follow ? fp_inc : {step, 8'd0}), .s(amp), .i(ci), .q(cq));
    assign code = {~ci[15], ci[14:4]};  // |ci| <= 32767: 12 bits, no clip

    always_ff @(posedge clk) begin
        if (got && word[31:24] == 8'h1B) begin
            mask  <= word[23:12];
            level <= word[11:0];
        end
        if (got && word[31:24] == 8'h1C) begin
            inv  <= word[23:12];
            same <= word[0];
        end
        if (got && word[31:24] == 8'h1F)
            follow <= word[0];
        if (got && word[31:24] == 8'h1E)
            amp <= word[15:0];
        if (got && word[31:24] == 8'h1D)
            step <= word[23:0];
        common <= common + {step, 8'd0};
        for (int i = 0; i < 12; i++) begin
            phase[i] <= phase[i] + (32'(444 + 3 * i) << 20);
            d[i]     <= mask[i] ? (same ? common[31] : phase[i][31]) ^ inv[i] : level[i];
        end
        if (amp != 0)
            d <= {code[8], code[9], code[11], code[10], code[7:0]};
    end
endmodule

`default_nettype wire
