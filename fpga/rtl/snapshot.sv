// Snapshots of the ADC: 4096 samples in a row into block RAM, sent out
// slowly in SPORT slots, then the next (docs/fpga/PLAN.md, step 7).
//
// Two clocks:
// - wclk, the ADC's (pll_dco.sv, 64.512 MHz): every sample is written,
//   round and round the RAM, unless hold is on. So once hold is on, the
//   RAM holds the last 4096 samples in a row, the oldest at wp.
// - MCLK with audio_clocks.sv's count: the frames out. A burst is BURST
//   frames, idle words but the last 2048:
//     FILL frames    hold off: the RAM fills (4096 samples take 63 us,
//                    three frames)
//     SETTLE frames  hold on: the writer stops; then wp is taken
//     2048 frames    two samples each, from wp on: the oldest first
//   About 23 bursts a second.
// hold crosses to wclk through two flip-flops; wp crosses back only once
// it has stood still for SETTLE - 1 frames (hundreds of wclk cycles).
//
// The words, for sport_out.sv, 24 bits of data at the top as the ARM gets
// them (SSIF5, through the SHARC):
//   {8'h5A, sample, 8'h00}  the burst's first sample (slot 0)
//   {8'h5B, sample, 8'h00}  each of the other 4095
//   0                        between bursts
`default_nettype none

module snapshot (
    input  logic        wclk,
    input  logic [15:0] sample,
    input  logic        clk,            // MCLK
    input  logic [7:0]  count,          // audio_clocks.sv's
    output logic [31:0] slot0 = '0,
    output logic [31:0] slot1 = '0
);
    localparam int FILL = 8;
    localparam int SETTLE = 8;
    localparam int FIRST = FILL + SETTLE;       // the first frame with samples
    localparam int BURST = FIRST + 2048;        // 43 ms

    logic [15:0] mem [0:4095];
    logic        hold = 1'b0;           // the frames' side: keep the RAM as it is

    // the ADC's side
    logic [11:0] wp = '0;               // where the next sample goes
    logic [1:0]  hold_w = '0;           // hold, brought over to wclk

    always_ff @(posedge wclk) begin
        hold_w <= {hold_w[0], hold};
        if (!hold_w[1]) begin
            mem[wp] <= sample;
            wp <= wp + 1'b1;
        end
    end

    // the frames' side
    logic [11:0] n = '0;               // the frame in the burst, 0..BURST-1
    logic [11:0] base = '0;             // wp, once the writer has stopped
    logic [11:0] ra = '0;
    logic [15:0] q = '0, s0 = '0, s1 = '0;
    logic [11:0] k;                     // the pair this frame sends

    assign k = n - 12'(FIRST);

    always_ff @(posedge clk)
        q <= mem[ra];

    always_ff @(posedge clk) begin
        // two RAM reads well before the frame's words are due (count 127)
        if (count == 8'd100)
            ra <= base + {k[10:0], 1'b0};
        if (count == 8'd102) begin
            s0 <= q;
            ra <= base + {k[10:0], 1'b1};
        end
        if (count == 8'd104)
            s1 <= q;

        // at count 127 the next frame's words, and the next frame
        if (count == 8'd127) begin
            if (n >= 12'(FIRST)) begin
                slot0 <= {(k == 0) ? 8'h5A : 8'h5B, s0, 8'h00};
                slot1 <= {8'h5B, s1, 8'h00};
            end else begin
                slot0 <= '0;
                slot1 <= '0;
            end
            if (n == 12'(FIRST - 1))
                base <= wp;             // hold on since frame FILL
            if (n == 12'(FILL - 1))
                hold <= 1'b1;
            if (n == 12'(BURST - 1))
                hold <= 1'b0;
            n <= n == 12'(BURST - 1) ? '0 : n + 1'b1;
        end
    end
endmodule

`default_nettype wire
