// The wide-FM discriminator: how far the phase turns from one sample to the
// next (fpga/model/wfm.py has it bit for bit).
//
// The angle of each sample comes from a CORDIC, one step a clock:
// - into the right half plane first: if x < 0, x and y change sign and
//   the angle starts at half a turn;
// - then 24 steps, each turning the point by atan(2^-i), towards y = 0,
//   and adding up the turns: the angle, in 2^32 a turn (ATAN below).
// The inputs come in 6 bits higher (room for the CORDIC's growth, 1.65,
// and for the bits the shifts lose). Then
//   d = angle[n] - angle[n-1]   (32 bits, wrapping)
// so d = +-2^31 is half a turn a sample: at 768 kHz, +-384 kHz. A station
// with 75 kHz of deviation swings d by about 0.2 of full scale. A sample
// takes 26 clocks; they come every 84.
`default_nettype none

module fm_disc (
    input  logic               clk,
    input  logic               tick,    // xi, xq are a new sample
    input  logic signed [23:0] xi,
    input  logic signed [23:0] xq,
    output logic signed [31:0] d = '0,
    output logic               done = 1'b0
);
    // atan(2^-i) / 2 pi * 2^32
    localparam logic [31:0] ATAN [0:23] = '{
        32'd536870912, 32'd316933406, 32'd167458907, 32'd85004756,
        32'd42667331,  32'd21354465,  32'd10679838,  32'd5340245,
        32'd2670163,   32'd1335087,   32'd667544,    32'd333772,
        32'd166886,    32'd83443,     32'd41722,     32'd20861,
        32'd10430,     32'd5215,      32'd2608,      32'd1304,
        32'd652,       32'd326,       32'd163,       32'd81};

    logic signed [31:0] x = '0, y = '0;
    logic [31:0] a = '0, prev = '0;     // this sample's angle; the one before
    logic [4:0]  i = '0;                // the step
    logic        busy = 1'b0, last = 1'b0;

    always_ff @(posedge clk) begin
        done <= 1'b0;
        last <= 1'b0;
        if (tick) begin
            x <= xi[23] ? -(32'(xi) <<< 6) : 32'(xi) <<< 6;
            y <= xi[23] ? -(32'(xq) <<< 6) : 32'(xq) <<< 6;
            a <= xi[23] ? 32'h8000_0000 : '0;
            i <= '0;
            busy <= 1'b1;
        end else if (busy) begin
            if (!y[31]) begin
                x <= x + (y >>> i);
                y <= y - (x >>> i);
                a <= a + ATAN[i];
            end else begin
                x <= x - (y >>> i);
                y <= y + (x >>> i);
                a <= a - ATAN[i];
            end
            i <= i + 5'd1;
            if (i == 5'd23) begin
                busy <= 1'b0;
                last <= 1'b1;
            end
        end
        if (last) begin                 // a is this sample's angle
            d <= a - prev;
            prev <= a;
            done <= 1'b1;
        end
    end
endmodule

`default_nettype wire
