// Simulation only: the AD9266 for long tests, in Verilog so that the
// simulator, not Python, makes every sample. From clk4 (four times the
// DCO) it makes the DCO and the eight DDR lines as docs/fpga/PINS.md has
// them (test_hf_rx.py does the same in Python):
//   quarter 0: the even bits of sample m     (taken at the DCO's rise)
//   quarter 1: DCO up
//   quarter 2: the odd bits of sample m + 1  (taken at its fall)
//   quarter 3: DCO down, the next sample
// The signal: amp * sin(phase), the phase stepping by inc each sample,
// frequency-modulated by a sine of step mod_inc and deviation dev (in the
// same units: 2^32 a turn a sample).
`default_nettype none

module tb_adc (
    input  logic        clk4,
    input  logic [31:0] inc,
    input  logic [31:0] mod_inc,
    input  logic [31:0] dev,
    input  logic [15:0] amp,
    output logic        dco = 1'b0,
    output logic [7:0]  d = '0
);
    logic signed [15:0] sine [0:4095];
    initial
        for (int i = 0; i < 4096; i++)
            sine[i] = 16'($rtoi(32767.0 * $sin(2.0 * 3.141592653589793 * i / 4096.0)));

    logic [1:0]  q = '0;
    logic [31:0] ph = '0, mph = '0;
    logic signed [15:0] cur = '0, nxt = '0;

    function automatic logic signed [15:0] sample(logic [31:0] p);
        return 16'((32'(amp) * 32'(sine[p[31:20]])) >>> 15);
    endfunction

    function automatic logic [7:0] even(logic [15:0] s);
        for (int i = 0; i < 8; i++)
            even[i] = s[14 - 2 * i];
    endfunction

    function automatic logic [7:0] odd(logic [15:0] s);
        for (int i = 0; i < 8; i++)
            odd[i] = s[15 - 2 * i];
    endfunction

    logic [31:0] step;
    assign step = inc + 32'((64'(signed'(dev)) * 64'(sine[mph[31:20]])) >>> 15);

    always_ff @(posedge clk4) begin
        q <= q + 2'd1;
        case (q)
            2'd0: d <= even(cur);
            2'd1: dco <= 1'b1;
            2'd2: d <= odd(nxt);
            2'd3: begin
                dco <= 1'b0;
                cur <= nxt;
                ph <= ph + step;
                mph <= mph + mod_inc;
                nxt <= sample(ph + step);
            end
        endcase
    end
endmodule

`default_nettype wire
