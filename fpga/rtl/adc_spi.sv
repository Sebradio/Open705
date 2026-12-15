// The AD9266's SPI, passed on as stock's FPGA does (docs/fpga/PINS.md,
// "The ADC's SPI goes through the FPGA"). Its pins are 1.8 V, the
// SHARC's 3.3 V: the SHARC's select (SCS_ADC), clock and data go out on
// bank 2 (P2, P1, N1). SDIO is one wire both ways: in a read (the
// instruction's first bit 1) the ADC answers after the 16-bit
// instruction, so from then on N1 is let go, and what the ADC puts on it
// goes back to the SHARC's MISO (C9) until the select rises. Outside the
// ADC's transfers MISO carries the SHARC's own data line (D9): the TX DAC
// is wired to that line directly and answers on it.

`default_nettype none

module adc_spi (
    input  logic clk,           // the TCXO's 64.512 MHz
    input  logic cs_n,          // SCS_ADC (C14), the SHARC's FLAG7
    input  logic sck,           // RBT_CK_IF (B4), as the pin reads
    input  logic sdio,          // RBT_DO_IF (D9), as the pin reads
    input  logic n1,            // N1 as the pin reads: the ADC's SDIO
    output logic n1_oe,         // N1 driven (with sdio)
    output logic miso           // to RBT_DI_IF (C9)
);
    logic [1:0] cs_s = '1, da_s = '0;   // synchronised to clk
    logic [2:0] ck_s = '0;              // and the clock's last level
    logic [4:0] bits = '0;              // clock edges since the select fell
    logic       rd = 1'b0;              // this transfer is a read

    always_ff @(posedge clk) begin
        cs_s <= {cs_s[0], cs_n};
        ck_s <= {ck_s[1:0], sck};
        da_s <= {da_s[0], sdio};
        if (cs_s[1]) begin
            bits <= '0;
            rd <= 1'b0;
        end else if (ck_s[2:1] == 2'b01 && bits != 5'd31) begin
            if (bits == 5'd0)
                rd <= da_s[1];          // R/W, the instruction's first bit
            bits <= bits + 5'd1;
        end
    end

    // let go just after the 16th rising edge: the ADC drives from the
    // falling edge after it (the SHARC reads at about 600 kHz)
    assign n1_oe = !(rd && bits >= 5'd16);
    assign miso  = cs_n ? sdio : n1;
endmodule

`default_nettype wire
