// The band scope's settings, from our own command words on RSPI3
// (rspi_word.sv). The ARM sends them with our FPGA only; the SHARC takes
// 18 and 19 too, for the FFT's scale (src/dsp/scope.c).
//   16 hhhhhh, 17 hhhhhh   the window's centre in Hz, 25 bits: the top
//                          byte's bit 0 is bit 24 (to 33.5 MHz)
//   18 ss RRRR             the decimation R (1 .. 16384) and the bits the
//                          CIC drops at its output, ss (6 bits)
//   19 ......              the span, for the SHARC only
// The centre becomes the scope NCO's step as in fp_freq.sv:
//   inc = (hz * K + 2^23) >> 24, K = round(2^56 / 64 512 000)
// tick is high every R-th clock: the scope CICs' combs run.
`default_nettype none

module scope_set (
    input  logic        clk,            // the ADC's
    input  logic [31:0] word,           // rspi_word.sv's
    input  logic        got,
    output logic [31:0] inc = '0,
    output logic [5:0]  shift = 6'd60,
    output logic [15:0] r = 16'd16384,
    output logic        tick
);
    localparam logic [30:0] K = 31'd1116964193;

    logic [24:0] hz = '0;
    logic [55:0] prod = '0;
    logic [15:0] n = '0;                // clocks into the decimation

    always_ff @(posedge clk) begin
        if (got && word[31:25] == 7'b0001011)           // 16, 17
            hz <= word[24:0];
        if (got && word[31:24] == 8'h18) begin
            shift <= word[21:16];
            r <= word[15:0] == '0 ? 16'd1 : word[15:0];
        end
        prod <= hz * K;
        inc <= 32'((prod + (56'd1 << 23)) >> 24);
        n <= tick || n >= r ? '0 : n + 16'd1;
    end

    assign tick = n == r - 16'd1;
endmodule

`default_nettype wire
