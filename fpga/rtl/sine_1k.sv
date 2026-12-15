// A 1 kHz sine at 48 kHz: 48 samples a period, a quarter of full scale,
// as 24-bit two's complement. step: the sample, 0..47. The table is
// round(0x200000 * sin(2 pi step / 48)), made by a line of Python.
`default_nettype none

module sine_1k (
    input  logic [5:0]  step,
    output logic [23:0] s
);
    always_comb
        case (step)
         0: s = 24'h000000;   1: s = 24'h042D45;   2: s = 24'h08483F;   3: s = 24'h0C3EF1;
         4: s = 24'h100000;   5: s = 24'h137AF9;   6: s = 24'h16A09E;   7: s = 24'h196327;
         8: s = 24'h1BB67B;   9: s = 24'h1D906C;  10: s = 24'h1EE8DD;  11: s = 24'h1FB9EB;
        12: s = 24'h200000;  13: s = 24'h1FB9EB;  14: s = 24'h1EE8DD;  15: s = 24'h1D906C;
        16: s = 24'h1BB67B;  17: s = 24'h196327;  18: s = 24'h16A09E;  19: s = 24'h137AF9;
        20: s = 24'h100000;  21: s = 24'h0C3EF1;  22: s = 24'h08483F;  23: s = 24'h042D45;
        24: s = 24'h000000;  25: s = 24'hFBD2BB;  26: s = 24'hF7B7C1;  27: s = 24'hF3C10F;
        28: s = 24'hF00000;  29: s = 24'hEC8507;  30: s = 24'hE95F62;  31: s = 24'hE69CD9;
        32: s = 24'hE44985;  33: s = 24'hE26F94;  34: s = 24'hE11723;  35: s = 24'hE04615;
        36: s = 24'hE00000;  37: s = 24'hE04615;  38: s = 24'hE11723;  39: s = 24'hE26F94;
        40: s = 24'hE44985;  41: s = 24'hE69CD9;  42: s = 24'hE95F62;  43: s = 24'hEC8507;
        44: s = 24'hF00000;  45: s = 24'hF3C10F;  46: s = 24'hF7B7C1;  47: s = 24'hFBD2BB;
        default: s = 24'h000000;
        endcase
endmodule

`default_nettype wire
