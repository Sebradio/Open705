# Installs the FPGA tools in WSL (Ubuntu-22.04): copies private\fpga\* and
# fpga\setup.sh to ~/fpga there (never through /mnt/e), then runs setup.sh.
#   powershell -NoProfile -ExecutionPolicy Bypass -File fpga\setup.ps1
$ErrorActionPreference = 'Stop'
$distro = 'Ubuntu-22.04'
$repo = Split-Path -Parent $PSScriptRoot
$wslHome = (wsl -d $distro --cd ~ -- bash -c 'echo $HOME').Trim()
$dst = "\\wsl.localhost\$distro" + ($wslHome -replace '/', '\') + '\fpga'
New-Item -ItemType Directory -Force "$dst\dl" | Out-Null
robocopy "$repo\private\fpga" "$dst\dl" /XO /NJH /NJS /NP | Out-Null
Copy-Item "$repo\fpga\setup.sh" "$dst\setup.sh"
wsl -d $distro --cd ~ -- bash fpga/setup.sh
