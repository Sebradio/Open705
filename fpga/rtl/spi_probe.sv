// A test for step 12 (docs/fpga/PLAN.md): which way the SHARC's SPI must
// go to reach the ADC (AD9266) and the TX DAC (AD9706), and whether a line
// of ours is the DAC's PIN/SPI/RESET. Chosen at run time by two of the
// ARM's words, so one build tries every way:
//
// Word 20 0l mdkc, each a hex digit (0: not used):
//   c  the bank-2 line that gets SCS_ADC (the SHARC's FLAG7, C14)
//   k  the bank-2 line that gets the SPI clock (RBT_CK_IF, B4)
//   d  the bank-2 line that gets the SPI data (RBT_DO_IF, D9); during a
//      read (first bit 1) it is let go after l instruction bytes, so the
//      part can answer on it
//   m  where the SHARC's MISO (C9) is fed from: 1..5 a bank-2 line, 6
//      D9 itself (the data line, for a part wired to it directly)
//   l  the instruction's length in bytes for the turn-round: 1 (the DAC)
//      or 2 (the ADC; also for 0)
//   Bank-2 lines: 1 J1, 2 J2, 3 N1, 4 P1, 5 P2.
//
// Word 21 0s xxxx: the lines in mask x (bits 0..4 bank 2's J1 J2 N1 P1
// P2, bits 5..8 A12 A13 B12 B13, bits 9..12 A6 B6 E8 F8) set by s:
// 0 let go, 1 low, 2 high, 3 a 1 us high pulse then low, 4 a 1 us low
// pulse then high. A line word 20 uses is word 20's.

`default_nettype none

module spi_probe (
    input  logic        clk,        // the TCXO's 64.512 MHz
    /* verilator lint_off UNUSEDSIGNAL */
    input  logic [31:0] word,       // the ARM's words (rspi_word.sv): bits 23..20 unused
    /* verilator lint_on UNUSEDSIGNAL */
    input  logic        got,
    input  logic        cs_n,       // SCS_ADC
    input  logic        sck,        // the SPI clock, as the pin reads
    input  logic        sdio,       // the SPI data, as the pin reads
    input  logic [4:0]  b2,         // bank 2's lines, as the pins read
    output logic [4:0]  b2_oe,
    output logic [4:0]  b2_o,
    output logic [7:0]  ln_oe,      // A12 A13 B12 B13 A6 B6 E8 F8
    output logic [7:0]  ln_o,
    output logic        miso_oe,
    output logic        miso
);
    logic [3:0]  c = '0, k = '0, d = '0, m = '0;
    logic        one = 1'b0;        // l = 1
    logic [12:0] mask = '0;
    logic [2:0]  s = '0;
    logic [6:0]  pulse = '0;        // counts 64 clocks (1 us) after word 21
    logic [1:0]  cs_s = '1, da_s = '0;  // synchronised
    logic [2:0]  ck_s = '0;             // and the clock's last level
    logic [4:0]  bits = '0;         // clock edges since the select fell
    logic        rd = 1'b0;         // this transfer is a read
    logic        turned;            // its data line is the part's now
    logic        lvl, drive;        // word 21's level, and whether it drives

    always_ff @(posedge clk) begin
        if (got && word[31:24] == 8'h20) begin
            c <= word[3:0];
            k <= word[7:4];
            d <= word[11:8];
            m <= word[15:12];
            one <= word[19:16] == 4'd1;
        end
        if (got && word[31:24] == 8'h21) begin
            mask <= word[12:0];
            s <= word[18:16];
            pulse <= '0;
        end else if (!pulse[6])
            pulse <= pulse + 7'd1;

        cs_s <= {cs_s[0], cs_n};
        ck_s <= {ck_s[1:0], sck};
        da_s <= {da_s[0], sdio};
        if (cs_s[1]) begin
            bits <= '0;
            rd <= 1'b0;
        end else if (ck_s[2:1] == 2'b01 && bits != 5'd31) begin
            if (bits == 5'd0)
                rd <= da_s[1];
            bits <= bits + 5'd1;
        end
    end
    assign turned = rd && bits >= (one ? 5'd8 : 5'd16);

    // word 21's lines
    always_comb begin
        drive = 1'b1;
        case (s)
            3'd1: lvl = 1'b0;
            3'd2: lvl = 1'b1;
            3'd3: lvl = !pulse[6];
            3'd4: lvl = pulse[6];
            default: begin
                lvl = 1'b0;
                drive = 1'b0;
            end
        endcase
    end
    assign ln_oe = drive ? mask[12:5] : 8'd0;
    assign ln_o  = {8{lvl}};

    // bank 2: word 20's relay first, else word 21
    always_comb
        for (int i = 0; i < 5; i++) begin
            if (c == 4'(i + 1)) begin
                b2_oe[i] = 1'b1;
                b2_o[i]  = cs_n;
            end else if (k == 4'(i + 1)) begin
                b2_oe[i] = 1'b1;
                b2_o[i]  = sck;
            end else if (d == 4'(i + 1)) begin
                b2_oe[i] = !turned;
                b2_o[i]  = sdio;
            end else begin
                b2_oe[i] = drive && mask[i];
                b2_o[i]  = lvl;
            end
        end

    assign miso_oe = m != 4'd0 && m <= 4'd6;
    always_comb
        case (m)
            4'd1: miso = b2[0];
            4'd2: miso = b2[1];
            4'd3: miso = b2[2];
            4'd4: miso = b2[3];
            4'd5: miso = b2[4];
            default: miso = sdio;
        endcase
endmodule

`default_nettype wire
