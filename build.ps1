param([switch]$NoAdjust)  # -NoAdjust builds v6.1 (no adjust mode / button hooks)
$ErrorActionPreference = 'Stop'
$sdk = if ($env:VITASDK) { $env:VITASDK } else { 'C:\vitasdk' }
$bin = Join-Path $sdk 'bin'
Set-Location $PSScriptRoot
New-Item -ItemType Directory -Force build | Out-Null

& "$bin\arm-vita-eabi-gcc.exe" '-Wl,-q' -std=gnu17 -Wall -Wextra -O2 -mcpu=cortex-a9 -mfpu=neon -mfloat-abi=hard -mthumb `
    -nostartfiles -nostdlib @(if ($NoAdjust) { '-DNO_ADJUST' }) main.c -o build\handitems.elf `
    -ltaihen_stub -lSceLibKernel_stub -lSceKernelModulemgr_stub -lSceIofilemgr_stub -lgcc
if ($LASTEXITCODE) { throw 'compile failed' }
& "$bin\vita-elf-create.exe" -e exports.yml build\handitems.elf build\handitems.velf
if ($LASTEXITCODE) { throw 'vita-elf-create failed' }
& "$bin\vita-make-fself.exe" -c build\handitems.velf build\handitems.suprx
if ($LASTEXITCODE) { throw 'vita-make-fself failed' }
Write-Host 'Built build\handitems.suprx'
