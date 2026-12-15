// A complex FIR filter that can decimate: I and Q through the same taps
// (fpga/model/ddc.py and wfm.py design them and have it bit for bit).
// Three uses:
//   TAPS 128, D  4, fir_taps.hex   step 8: 192 kHz to 48 kHz, flat to 18
//                                  kHz, down 90 dB from 30 kHz, 2 dB of
//                                  gain (hf_rx.sv)
//   TAPS  64, D  1, wfm_chan.hex   wide FM's channel at 768 kHz: flat to
//                                  100 kHz, down from 150 kHz (wfm_rx.sv)
//   TAPS 256, D 16, wfm_audio.hex  wide FM's audio, 768 to 48 kHz: flat to
//                                  15 kHz, down from 33 kHz (Q unused)
//
// TAPS taps of 18 bits (the last one 0), summing to 2^18 for unity gain
// (fir_taps.hex: 2 dB more, fpga/model/ddc.py's HF_GAIN). The
// inputs (I and Q side by side) go round a RAM of 2 TAPS; after every
// D-th input one multiplier each for I and Q works through the newest
// TAPS of them, a tap a clock:
//   y = sum_k tap[k] x[newest - k] >>> 18, kept to 24 bits
// That takes TAPS clocks and a few for the pipeline. Inputs may come
// meanwhile (the audio's every 84 clocks): they go to the other half of
// the RAM, past the newest, where the run does not read.
//
// The pipeline, a clock each: read the RAM and the taps; multiply; add.
// done is high for one clock when yi and yq are new.
`default_nettype none

module fir #(
    parameter int    TAPS = 128,
    parameter int    D = 4,                     // decimation
    parameter        TAPFILE = "fir_taps.hex"   // (Quartus takes no "string" here)
) (
    input  logic               clk,
    input  logic               tick,    // xi, xq are a new input
    input  logic signed [23:0] xi,
    input  logic signed [23:0] xq,
    output logic signed [23:0] yi = '0,
    output logic signed [23:0] yq = '0,
    output logic               done = 1'b0
);
    localparam int AB = $clog2(TAPS);           // a tap's number
    localparam int NB = D > 1 ? $clog2(D) : 1;  // inputs since the last run
    localparam int SB = 42 + AB;                // the sums
    localparam int VB = SB - 18;                // a sum >>> 18
    localparam int WB = AB + 1;                 // the RAM's address

    logic signed [17:0] taps [0:TAPS - 1];
    initial $readmemh(TAPFILE, taps);
    logic [47:0] ram [0:2 * TAPS - 1] = '{default: '0};

    logic [AB:0]   wp = '0;             // where the next input goes
    logic [NB-1:0] n = '0;
    logic          run = 1'b0;          // reading
    logic [AB:0]   base = '0;           // the newest input
    logic [AB-1:0] k = '0;              // the tap
    logic          v1 = 1'b0, f1 = 1'b0, l1 = 1'b0;     // stage 1: valid, first, last
    logic          v2 = 1'b0, f2 = 1'b0, l2 = 1'b0;
    logic          l3 = 1'b0;
    logic [47:0]   x = '0;
    logic signed [17:0] h = '0;
    logic signed [41:0] pi = '0, pq = '0;
    logic signed [SB-1:0] ai = '0, aq = '0;

    // a sum >>> 18 (its bits from 18 up), kept to 24 bits
    function automatic logic signed [23:0] clip(logic signed [VB-1:0] v);
        if (v > VB'(32'sd8388607))
            return 24'sd8388607;
        if (v < VB'(-32'sd8388608))
            return -24'sd8388608;
        return 24'(v);
    endfunction

    always_ff @(posedge clk) begin
        if (tick) begin
            ram[wp] <= {xi, xq};
            wp <= wp + 1'b1;
            n <= n == NB'(D - 1) ? '0 : n + 1'b1;
        end
        if (tick && n == NB'(D - 1)) begin
            run <= 1'b1;
            base <= wp;
            k <= '0;
        end else if (run) begin
            k <= k + 1'b1;
            if (k == AB'(TAPS - 1))
                run <= 1'b0;
        end
        // 1: read
        x <= ram[base - WB'(k)];
        h <= taps[k];
        v1 <= run;
        f1 <= run && k == '0;
        l1 <= run && k == AB'(TAPS - 1);
        // 2: multiply
        pi <= $signed(x[47:24]) * h;
        pq <= $signed(x[23:0]) * h;
        v2 <= v1;
        f2 <= f1;
        l2 <= l1;
        // 3: add
        if (v2) begin
            ai <= (f2 ? '0 : ai) + SB'(pi);
            aq <= (f2 ? '0 : aq) + SB'(pq);
        end
        l3 <= l2;
        // 4: out
        done <= l3;
        if (l3) begin
            yi <= clip(ai[SB-1:18]);
            yq <= clip(aq[SB-1:18]);
        end
    end
endmodule

`default_nettype wire
