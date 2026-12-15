// The transmitter's NCO and mixer: complex baseband up to a real signal,
//   y = (i cos(phase) + q sin(phase)) >>> 17,
// one table (nco_cos.hex, as ddc_mix.sv: cos(2 pi a / 4096) (2^17 - 1))
// read at two places, sin(x) = cos(x - 90 degrees).
//
// Why + q sin: the SHARC sends a signal z as slot 0 Re z, slot 1 -Im z
// (src/dsp/tx.c: stock's FPGA inverts the spectrum), and the RF wanted is
// Re(z e^(j phase)) = Re z cos - Im z sin = i cos + q sin.
//
// With |i + jq| < 2^17, |sum| < 2^34 and y fits its 18 bits; if a peak
// goes over (the CIC's overshoot), y is clipped, not wrapped.
//
// y follows i and q four clocks later.
`default_nettype none

module tx_mix (
    input  logic               clk,
    input  logic [31:0]        inc,
    input  logic signed [17:0] i,
    input  logic signed [17:0] q,
    output logic signed [17:0] y = '0
);
    logic signed [17:0] cos_rom [0:4095];
    initial $readmemh("nco_cos.hex", cos_rom);

    logic [31:0]        phase = '0;
    logic [11:0]        a;
    logic signed [17:0] c = '0, sn = '0, i1 = '0, q1 = '0;
    /* verilator lint_off UNUSEDSIGNAL */
    logic signed [35:0] pi = '0, pq = '0;
    logic signed [36:0] sum;
    /* verilator lint_on UNUSEDSIGNAL */

    assign a = phase[31:20];
    assign sum = 37'(pi) + 37'(pq);

    always_ff @(posedge clk) begin
        phase <= phase + inc;
        c  <= cos_rom[a];
        sn <= cos_rom[a - 12'd1024];
        i1 <= i;
        q1 <= q;
        pi <= i1 * c;
        pq <= q1 * sn;
        if (sum[36:34] == 3'b000 || sum[36:34] == 3'b111)
            y <= sum[34:17];
        else
            y <= sum[36] ? -18'sd131071 : 18'sd131071;
    end
endmodule

`default_nettype wire
