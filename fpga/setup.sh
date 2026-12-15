#!/bin/bash
# Installs the FPGA tools into ~/fpga (no root needed), from the files in
# ~/fpga/dl that fpga/setup.ps1 copies there from the repo's private/fpga:
#
#   oss-cad-suite*.tgz        Icarus, Verilator, Yosys, GTKWave (YosysHQ)
#   QuartusLiteSetup-*.run    Quartus Prime Lite for Linux (1.85 GB)
#   cyclone10lp-*.qdz         its Cyclone 10 LP device files, same version
#   qinst-lite-linux-*.run    Altera's small online installer (altera.com);
#                             used only when the big .run is missing: it
#                             downloads that into ~/fpga/dl, and the big .run
#                             should then be copied back to private/fpga
#
# Then: . ~/fpga/env.sh  puts everything on PATH.
set -e
D=~/fpga
DL=$D/dl
mkdir -p $D
rm -f $DL/*:Zone.Identifier   # Windows download marks, copied as files

cat > $D/env.sh <<'EOF'
# . ~/fpga/env.sh: the FPGA tools on PATH. The OSS CAD Suite goes last:
# its own python3 and cocotb are built for a newer glibc than Ubuntu
# 22.04's, so a Verilator model linked against them does not link. The
# system's python3, with cocotb from pip (~/.local), comes first.
export PATH="$HOME/.local/bin:$PATH:$HOME/fpga/oss-cad-suite/bin"
if [ -d "$HOME/fpga/quartus/quartus/bin" ]; then
    export PATH="$HOME/fpga/quartus/quartus/bin:$PATH"
fi
EOF

# simulation
if [ ! -d $D/oss-cad-suite ]; then
    t=$(ls $DL/oss-cad-suite*.tgz | head -1)
    echo "unpacking $t"
    tar xzf "$t" -C $D
fi
. $D/env.sh
/usr/bin/python3 -c 'import cocotb' 2>/dev/null || /usr/bin/python3 -m pip install --user -q cocotb

# Quartus: unattended, into ~/fpga/quartus; it picks up the .qdz next to it
if [ ! -x $D/quartus/quartus/bin/quartus_sh ]; then
    run=$(ls $DL/QuartusLiteSetup-*-linux.run 2>/dev/null | head -1)
    if [ -n "$run" ]; then
        ls $DL/cyclone10lp-*.qdz >/dev/null 2>&1 || { echo "no cyclone10lp-*.qdz next to $run"; exit 1; }
        chmod +x "$run"
        "$run" --mode unattended --accept_eula 1 --installdir $D/quartus
    elif q=$(ls $DL/qinst-lite-linux-*.run 2>/dev/null | head -1) && [ -n "$q" ]; then
        # downloads what is not already in $DL, then installs
        chmod +x "$q"
        "$q" --nox11 -- --cli --accept-eula --download-dir $DL \
            --install-dir $D/quartus --components quartus,cyclone10lp
    else
        echo "Quartus: no QuartusLiteSetup-*-linux.run in private/fpga yet (see docs/fpga/TOOLS.md)"
    fi
fi
. $D/env.sh

echo "-- versions"
iverilog -V 2>&1 | head -1
verilator --version
yosys -V
python3 -c 'import cocotb; print("cocotb", cocotb.__version__)'
if command -v quartus_sh >/dev/null; then quartus_sh --version | head -2; fi
