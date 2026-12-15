// Step 12 of docs/fpga/PLAN.md: the transmitter, at the TCXO's clock
// (X_T9, the DAC's clock too). The SHARC's transmit IF (sport_in.sv: 48
// kHz, slot 0 I, slot 1 Q, 32 bits) goes up to 64.512 MHz (cic_interp.sv,
// R 1344), to the frequency the sub-CPU sends (fp_freq.sv, as the
// receiver), and out to the AD9706 as 12-bit offset binary (its register
// 2 = 0, as stock's SHARC writes it).
//
// Full scale: |z| = 1 from the SHARC is 0.742 of the DAC's full scale
// (the CIC's gain, 1344^4 / 2^42).
//
// The DAC gets mid-scale (no current change: no RF) unless all of these:
// - the ARM's 00 word has its transmit bit (23) set (rspi_word.sv);
// - frames came from the SHARC within the last 2^16 clocks (1 ms): a
//   watchdog, should the SPORT stop;
// - the frequency is below 25 MHz. From 25 MHz up the sub-CPU's word is
//   the receiver's IF, not the frequency, and the transmit IF for 28 MHz,
//   50 MHz, 144 and 430 MHz is not known yet: nothing goes out there,
//   unless vu_ok (a test).
//
// new comes from MCLK's domain with slot0 and slot1, which then stand for
// a whole frame (1344 of our clocks); its toggle is taken through two
// flip-flops, and the slots when it has changed.
`default_nettype none

module tx (
    input  logic        clk,            // X_T9, 64.512 MHz
    input  logic        tog,            // flips with each frame (MCLK's domain)
    /* verilator lint_off UNUSEDSIGNAL */
    input  logic [31:0] slot0,          // I: its top 18 bits taken
    input  logic [31:0] slot1,          // Q
    /* verilator lint_on UNUSEDSIGNAL */
    input  logic [31:0] inc,            // fp_freq.sv's step
    input  logic        on,             // the 00 word's transmit bit
    input  logic        vu_ok,          // a test: also from 25 MHz up (trx.sv's word 1B)
    input  logic [23:0] fix_step,       // a test: not 0, the frequency instead of inc (trx.sv's word 1D)
    input  logic        fix_iq,         // a test: a constant I = 0.25 instead of the SHARC's (word 1C)
    output logic [11:0] code = 12'h800  // to the DAC: DB11 .. DB0
);
    localparam logic [31:0] INC_25M = 32'd1664406349;   // 25 MHz: 25e6 * 2^32 / 64.512e6

    logic [2:0]         t = '0;
    logic               tick, tick1 = 1'b0;   // tick1: xi, xq are new
    logic signed [17:0] xi = '0, xq = '0, yi, yq;
    /* verilator lint_off UNUSEDSIGNAL */
    logic signed [17:0] y;              // its top 12 bits to the DAC
    /* verilator lint_on UNUSEDSIGNAL */
    logic [16:0]        idle = '1;      // clocks since the last frame (stops at the top)
    logic               live;
    logic [31:0]        f;              // the frequency used: inc, or the test's

    assign tick = t[2] != t[1];
    assign f = fix_step != 0 ? {fix_step, 8'd0} : inc;
    assign live = on && !idle[16] && (f < INC_25M || vu_ok);

    always_ff @(posedge clk) begin
        t <= {t[1:0], tog};
        tick1 <= tick;
        if (tick) begin
            xi <= fix_iq ? 18'sd32768 : slot0[31:14];
            xq <= fix_iq ? 18'sd0 : slot1[31:14];
            idle <= '0;
        end else if (!idle[16])
            idle <= idle + 17'd1;
        code <= live ? {~y[17], y[16:6]} : 12'h800;
    end

    cic_interp ci (.clk, .tick(tick1), .x(xi), .y(yi));
    cic_interp cq (.clk, .tick(tick1), .x(xq), .y(yq));
    tx_mix mix (.clk, .inc(f), .i(yi), .q(yq), .y);
endmodule

`default_nettype wire
