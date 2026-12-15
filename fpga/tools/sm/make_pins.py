#!/usr/bin/env python3
"""Make fpga/pins.csv from the traced page (p83.trace, p83.html) and the
nets read off the schematic by eye (NETS below).

    make_pins.py p83.trace p83.html > pins.csv
"""
import re, sys, csv

trace, htmlf = sys.argv[1], sys.argv[2]

# Read by eye from service manual p83 (and p80, p81, p86, p77 for the far
# ends). dir is from the FPGA's side: in, out, bidir, or out? when inferred.
# (net, dir, via, far end, note)
NETS = {
    # bank 1
    'C2': ('DFR_WFM', 'out', 'R533 22', 'SHARC DAI (SPORT4B)', 'WFM audio to the SHARC'),
    'D1': ('DFR_RXIF', 'out', 'R534 22', 'SHARC DAI (SPORT4A)', 'main RX IQ to the SHARC'),
    'G2': ('DFR_SCIF', 'out', 'R535 22', 'SHARC DAI (SPORT3A)', 'band scope samples to the SHARC'),
    'G1': ('DFX_TXIF', 'in', '', 'SHARC DAI (SPORT2A)', 'TX IQ from the SHARC'),
    'H2': ('RBT_DI', 'in', '', 'image flash IC553 SO, ARM P4_3', 'configuration DATA0'),
    'H1': ('RBT_CK', 'in', '', 'ARM P4_0 (RSPI4 clock)', 'configuration DCLK'),
    'F4': ('RBT_ST', 'out', '', 'ARM P2_3', 'nSTATUS'),
    'H5': ('RBT_CFG', 'in', '', 'ARM P2_2', 'nCONFIG'),
    'J3': ('GND', 'in', '', '', 'nCE tied low'),
    'H4': ('FPTDI', 'in', 'R552 22, IC552', 'JTAG point (J551?)', 'TDI, 100k pull-up'),
    'H3': ('FPTCK', 'in', 'R551 22, IC551', 'JTAG point (J551?)', 'TCK, 1k pull-down'),
    'J5': ('FPTMS', 'in', 'R553 22, IC552', 'JTAG point (J551?)', 'TMS, 100k pull-up'),
    'J4': ('FPTDO', 'out', '', 'JTAG point (J551?)', 'TDO'),
    # bank 8
    'A3': ('FRM', 'out', 'R536 22', 'ARM P2_9, SHARC, C5517, codecs', '48 kHz frame'),
    'A2': ('MCLK', 'out', 'R537 22', 'SHARC CLKIN, C5517, codecs', 'master clock (12.288 MHz at the SHARC)'),
    'B3': ('BCLK', 'out', 'R544 22', 'ARM P2_8, SHARC, C5517, codecs', 'bit clock'),
    'B4': ('RBT_CK_IF', 'bidir', 'R538 22', 'SHARC SPI clock; ADC/DAC SPI', 'FPGA drives it while the SHARC boots; afterwards the SHARC (master) does: release it'),
    'B7': ('RBT_CS_IF', 'bidir', 'R541 22', 'SHARC SPI select', 'as RBT_CK_IF'),
    'A4': ('DSPCS', 'in', '', 'ARM P3_1', 'RSPI3 select of the FPGA'),
    'B5': ('DSPR', 'in', '', 'ARM P3_2 (RSPI3 MOSI)', 'ARM to FPGA/SHARC data'),
    'A5': ('DSPCK', 'in', '', 'ARM P3_0 (RSPI3 clock)', ''),
    'A7': ('PSVS', 'in', '', 'ARM P7_3, SHARC DPI_P12 and DATA0', ''),
    'B6': ('DCCLK1_P', 'out', 'R539 22', 'IC2 ADP2370 SYNC (p80)', 'DC-DC sync clock; 100k pull-down there'),
    'A6': ('DCCLK1_N', 'out', 'R540 22', 'IC1 TPS62110 SYNC (p80)', 'DC-DC sync clock; 100k pull-down there'),
    'F8': ('DCCLK2_P', 'out', 'R542 22', 'DC-DC near L42 (p80)', 'DC-DC sync clock'),
    'E8': ('DCCLK2_N', 'out', 'R543 22', 'IC501 TPS62300 MODE/SYNC (p83)', 'sync of a DC-DC on this page (FPGA core supply?)'),
    # bank 7
    'D9': ('RBT_DO_IF', 'bidir', 'R526 22', 'SHARC SPI; ADC/DAC SPI', 'drawn bidirectional on p81; release after boot'),
    'C9': ('RBT_DI_IF', 'out', 'R527 22', 'SHARC SPI', 'drawn FPGA to SHARC on p81'),
    'B10': ('RBT_CS', 'in', 'R528 22', 'ARM P4_1 (RSPI4 select)', ''),
    'A10': ('RBT_CK', 'in', 'R529 22', 'ARM P4_0 (RSPI4 clock)', 'same net as H1'),
    'B11': ('RBT_DO', 'in', 'R530 22', 'ARM P4_2 (RSPI4 MOSI)', ''),
    'A11': ('RBT_DI', 'in', '', 'image flash SO, ARM P4_3', 'same net as H2'),
    'B12': ('RBT_CS_DV', 'out?', '', 'C5517 boot SPI', 'the C5517 boots as SPI master: direction to check'),
    'A12': ('RBT_CK_DV', 'in?', '', 'C5517 boot SPI', 'as RBT_CS_DV'),
    'B13': ('RBT_DO_DV', 'in?', '', 'C5517 boot SPI', 'as RBT_CS_DV'),
    'A13': ('RBT_DI_DV', 'out?', 'R531 22', 'C5517 boot SPI', 'as RBT_CS_DV'),
    'D14': ('HSK0', 'in', '', 'ARM P7_6, SHARC DATA2', 'drawn SHARC to FPGA on p81'),
    'C14': ('SCS_ADC', 'in', '', 'SHARC FLAG7', 'the ADC SPI select'),
    # bank 6
    'C15': ('AMS', 'out', '', 'ALC-CTRL Q1055/Q1056 (p77, p86 Q1054)', 'TX ALC control'),
    'C16': ('HF_FILS', 'out', '', 'into the RX ADC block (p82, not drawn)', 'HF filter select, probably'),
    'G16': ('NASBS', 'out', '', 'ALC-CTRL Q1053/Q1051 (p77, p86)', 'TX ALC control'),
    'H14': ('RBT_BT', 'out', '', 'ARM P2_7; LED via Q521', 'CONF_DONE; 100k pull-up R545'),
    'H12': ('GND', 'in', '', '', 'MSEL1 tied low'),
    'H13': ('GND', 'in', '', '', 'MSEL0 tied low'),
    'G12': ('1R8V', 'in', '', '', 'MSEL2 tied high'),
    # bank 5
    'K15': ('FP_STB', 'in', '', 'front-unit serial (sub-CPU page, p86)', 'drawn toward the FPGA'),
    'K16': ('FP_CLK', 'in', '', 'front-unit serial (sub-CPU page, p86)', 'drawn toward the FPGA'),
    'L16': ('FP_TXD', 'in', '', 'front-unit serial (sub-CPU page, p86)', 'drawn toward the FPGA'),
}

VCCIO = {1: '3.3?', 2: '1.8', 3: '1.8', 4: '3.3', 5: '3.3', 6: '3.3', 7: '3.3', 8: '3.3?'}

# which bank each ball's symbol is: the IOBANK_n label under its column
html = open(htmlf).read()
words = [(float(a), float(b), float(c), float(d), t) for a, b, c, d, t in
         re.findall(r'<word xMin="([\d.]+)" yMin="([\d.]+)" xMax="([\d.]+)" yMax="([\d.]+)">([^<]*)</word>', html)]
banks = [w for w in words if w[4].startswith('IOBANK_')]
def bank_of(ball):
    for w in words:
        if w[4] == ball and abs((w[3] - w[1]) - 6.7) < 0.3:
            below = [b for b in banks if b[1] > w[1] and -10 < b[0] - w[0] < 200]
            if below:
                return int(min(below, key=lambda b: b[1])[4].split('_')[1])
    return None

POWER = re.compile(r'^(VCCIO\d|VCCINT|VCCA\d|VCCD_PLL\d|GND|GNDA\d)$')
out = csv.writer(sys.stdout, lineterminator='\n')
out.writerow(['ball', 'bank', 'vccio', 'pin', 'net', 'dir', 'series', 'far_end', 'note'])
rows = []
for line in open(trace):
    m = re.match(r'^([A-T]\d+)\s+(\S+)\s+(.*)$', line)
    if not m:
        continue
    ball, pin, rest = m.groups()
    bank = bank_of(ball)
    if ball in NETS:
        net, d, via, far, note = NETS[ball]
    elif POWER.match(pin):
        net, d, via, far, note = (pin, 'power', '', '', '')
    elif 'NC (X)' in rest:
        net, d, via, far, note = ('', 'nc', '', '', 'X on the schematic')
    elif 'STUB' in rest:
        net, d, via, far, note = ('?', 'hidden', '', 'RX ADC / TX DAC block (not drawn)',
                                  'pin line with no wire and no X: a connection the manual leaves out')
    else:
        net, d, via, far, note = ('?', '?', '', '', 'to check: ' + rest.strip())
    if pin.startswith(('VREFB', 'RUP', 'RDN')) and d == 'nc':
        note = 'X on the schematic (reference pin, unused)'
    rows.append((ball, bank if bank and not POWER.match(pin) else '', VCCIO.get(bank, '') if bank and not POWER.match(pin) else '',
                 pin, net, d, via, far, note))
def key(r):
    return (r[0][0], int(r[0][1:]))
for r in sorted(rows, key=key):
    out.writerow(r)
