// The band scope's samples to the SHARC (SPORT3A, DFR_SCIF), in stock's
// format (src/dsp/scope.c): every 1600 frames (33.3 ms)
//   7FFFFF00 7FFFFF00          a marker frame
//   I Q ... (1024 frames)      the newest 1024 samples, the oldest first,
//                              24 bits at the top of each slot
//   80000000 80000000          idle frames until the next burst
//
// Two clocks, as snapshot.sv:
// - wclk, the ADC's: each sample from the scope CICs (wr) goes round a RAM
//   of 4096, unless hold is on;
// - MCLK with audio_clocks.sv's count: the frames.
// At frame MARK - 1 the reader takes base = where the writer stands, less
// 1024: the newest 1024 samples. It sends sample k in frame MARK + 1 + k.
// Meanwhile (1024 frames, 21 ms) the writer goes on, into the 3072 older
// places, which the reader does not need: fine up to 144 kHz (R >= 448,
// slow). Faster, hold stops the writer from frame 0 until the burst has
// gone; between bursts (571 frames, 12 ms) it fills the RAM again many
// times over. hold crosses to wclk through two flip-flops; wp comes back
// in Gray code (one bit changes a step) through two more, so even while it
// moves base is at most a sample or two behind: the burst only starts
// that much earlier.
`default_nettype none

module scope_burst (
    input  logic               wclk,
    input  logic               wr,      // si, sq are a new sample
    input  logic signed [23:0] si,
    input  logic signed [23:0] sq,
    input  logic               slow,    // R >= 448: 144 kHz or less
    input  logic               clk,     // MCLK
    input  logic [7:0]         count,   // audio_clocks.sv's
    output logic [31:0]        slot0 = '0,
    output logic [31:0]        slot1 = '0
);
    localparam int MARK = 4;            // the marker frame
    localparam int LAST = MARK + 1024;  // the last sample's frame
    localparam int BURST = 1600;

    logic [47:0] mem [0:4095];
    logic        hold = 1'b0;

    // the ADC's side
    logic [11:0] wp = '0;               // where the next sample goes
    logic [11:0] wg = '0;               // wp in Gray code
    logic [1:0]  hold_w = '0;

    always_ff @(posedge wclk) begin
        hold_w <= {hold_w[0], hold};
        wg <= wp ^ (wp >> 1);
        if (wr && !hold_w[1]) begin
            mem[wp] <= {si, sq};
            wp <= wp + 1'b1;
        end
    end

    // the frames' side
    logic [10:0] n = '0;                // the frame in the burst
    logic [11:0] base = '0, ra = '0;
    logic [11:0] wg1 = '0, wg2 = '0;    // wg, brought over to MCLK
    logic [11:0] wb;                    // and back from Gray code

    always_comb
        for (int i = 0; i < 12; i++)
            wb[i] = ^(wg2 >> i);        // bit i: the XOR of Gray bits i and up
    logic [47:0] q = '0;
    logic [9:0]  k;                     // the sample this frame sends

    assign k = 10'(n - 11'(MARK + 1));

    always_ff @(posedge clk)
        q <= mem[ra];

    always_ff @(posedge clk) begin
        wg1 <= wg;
        wg2 <= wg1;
        if (count == 8'd100)            // the read, well before count 127
            ra <= base + 12'(k);
        if (count == 8'd127) begin
            if (n == 11'(MARK)) begin
                slot0 <= 32'h7FFF_FF00;
                slot1 <= 32'h7FFF_FF00;
            end else if (n > 11'(MARK) && n <= 11'(LAST)) begin
                slot0 <= {q[47:24], 8'h00};
                slot1 <= {q[23:0], 8'h00};
            end else begin
                slot0 <= 32'h8000_0000;
                slot1 <= 32'h8000_0000;
            end
            if (n == '0)
                hold <= !slow;
            if (n == 11'(MARK - 1))
                base <= wb - 12'd1024;
            if (n == 11'(LAST))
                hold <= 1'b0;
            n <= n == 11'(BURST - 1) ? '0 : n + 11'd1;
        end
    end
endmodule

`default_nettype wire
