// The NCO and the mixer (fpga/model/ddc.py has them bit for bit).
//
// The phase steps by inc each clock (32 bits). One table of 4096 18-bit
// values, cos(2 pi a / 4096) * (2^17 - 1) (nco_cos.hex, made by ddc.py),
// gives both: cos at the phase's top 12 bits, sin a quarter turn back:
// sin(x) = cos(x - 90 degrees).
//   i = s * cos >>> 16,  q = s * sin >>> 16
// A tone of amplitude A comes out at baseband with amplitude A (the 2 of
// 2 cos x cos y = cos(x - y) + ... is the >>> 16 instead of 17).
//
// I + jQ = s e^(+j phase): a station above the tuned frequency comes out at
// a negative frequency, the mirrored spectrum stock's FPGA sends
// (docs/ic705/DSP.md, "The main receiver's IQ"), so the SHARC's code takes
// it as it is.
//
// Sample s of clock n meets the table value of the phase at clock n; i
// and q follow two clocks later.
`default_nettype none

module ddc_mix (
    input  logic               clk,
    input  logic [31:0]        inc,
    input  logic signed [15:0] s,
    output logic signed [17:0] i,
    output logic signed [17:0] q
);
    logic signed [17:0] cos_rom [0:4095];
    initial $readmemh("nco_cos.hex", cos_rom);

    logic [31:0]        phase = '0;
    logic [11:0]        a;
    logic signed [17:0] c = '0, sn = '0;
    logic signed [15:0] s1 = '0;
    /* verilator lint_off UNUSEDSIGNAL */
    logic signed [33:0] pi = '0, pq = '0;       // the low 16 bits dropped
    /* verilator lint_on UNUSEDSIGNAL */

    assign a = phase[31:20];

    always_ff @(posedge clk) begin
        phase <= phase + inc;
        c  <= cos_rom[a];
        sn <= cos_rom[a - 12'd1024];
        s1 <= s;
        pi <= s1 * c;
        pq <= s1 * sn;
    end

    assign i = pi[33:16];
    assign q = pq[33:16];
endmodule

`default_nettype wire
