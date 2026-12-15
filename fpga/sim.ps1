# Runs the cocotb testbenches in WSL on a copy of fpga\ (not from E:).
#   powershell -NoProfile -ExecutionPolicy Bypass -File fpga\sim.ps1 [test]
param([string]$Test = 'all')
$ErrorActionPreference = 'Stop'
$distro = 'Ubuntu-22.04'
$repo = Split-Path -Parent $PSScriptRoot
$wslHome = (wsl -d $distro --cd ~ -- bash -c 'echo $HOME').Trim()
$dst = "\\wsl.localhost\$distro" + ($wslHome -replace '/', '\') + '\fpga\src'
robocopy "$repo\fpga" $dst /MIR /XD build tools /NJH /NJS /NP | Out-Null
wsl -d $distro --cd ~ -- bash -c ". ~/fpga/env.sh && cd ~/fpga/src/sim && make $Test"
