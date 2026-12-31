# Read-only installed toolchain check, no downloads or installs.
$ErrorActionPreference = 'Stop'
Write-Host "OS: $([System.Environment]::OSVersion.VersionString) / architecture: $env:PROCESSOR_ARCHITECTURE"
$vswhere = Join-Path ${env:ProgramFiles(x86)} 'Microsoft Visual Studio\Installer\vswhere.exe'
$vs = $null
if (Test-Path -LiteralPath $vswhere) {
  $vs = & $vswhere -latest -products '*' -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath | Select-Object -First 1
}
Write-Host "Visual Studio C++ Build Tools: $vs"
if ($vs) {
  $dev = Join-Path $vs 'Common7\Tools\VsDevCmd.bat'
  Write-Host "VsDevCmd: $dev / exists $(Test-Path -LiteralPath $dev)"
  Get-ChildItem (Join-Path $vs 'VC\Tools\MSVC') -Directory -ErrorAction SilentlyContinue | Select-Object -ExpandProperty Name
}
$kit = Join-Path ${env:ProgramFiles(x86)} 'Windows Kits\10\Lib'
if (Test-Path -LiteralPath $kit) { Get-ChildItem $kit -Directory | ForEach-Object { Write-Host "Windows SDK: $($_.Name) kernel32=$(Test-Path (Join-Path $_.FullName 'um\x64\kernel32.lib')) UCRT=$(Test-Path (Join-Path $_.FullName 'ucrt\x64\ucrt.lib'))" } }
foreach($name in 'clang.exe','lld-link.exe','blood.exe') {
  $cmd = Get-Command $name -ErrorAction SilentlyContinue
  if ($cmd) { Write-Host "$name : $($cmd.Source)" } else { Write-Host "$name : not on PATH" }
}
$llvm = Join-Path $env:ProgramFiles 'LLVM\bin'
if (Test-Path $llvm) { Write-Host "LLVM: $llvm clang=$(Test-Path (Join-Path $llvm 'clang.exe')) lld-link=$(Test-Path (Join-Path $llvm 'lld-link.exe'))" }
