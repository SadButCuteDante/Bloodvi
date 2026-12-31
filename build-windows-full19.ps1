# Reviewed Full19 native Windows x64 app build recipe; exact verified runtime required.
# Source-only recipe prepared from the native-tested checkpoint. It has not been rerun with these path parameters.
# No SDK installation or license acceptance. Run in x64 Native Tools PowerShell prompt.
[CmdletBinding()]
param([Parameter(Mandatory=$true)][string]$WorkRoot,[string]$LlvmBin='', [string]$BloodZip='', [string]$DependencyCache='', [Parameter(Mandatory=$true)][string]$RuntimeRoot, [Parameter(Mandatory=$true)][string]$RuntimeClosure)
$ErrorActionPreference='Stop'
if ($env:OS -ne 'Windows_NT' -or $env:PROCESSOR_ARCHITECTURE -ne 'AMD64') { throw 'Windows x64 is required.' }
$Source = $PSScriptRoot
$RuntimeRoot=(Resolve-Path -LiteralPath $RuntimeRoot).Path
$RuntimeClosure=(Resolve-Path -LiteralPath $RuntimeClosure).Path
# Only exact reviewed Full19 manifest, no arbitrary runtime substitution in this release recipe.
if((Get-FileHash -LiteralPath $RuntimeClosure -Algorithm SHA256).Hash.ToLowerInvariant() -ne 'dd396dc10ebac006c7ac85062facccde6e0c8cd6bb22728d2f4767bab6c9fce7'){throw 'Full19 runtime closure manifest SHA mismatch'}
$RuntimeManifest=Get-Content -LiteralPath $RuntimeClosure -Raw | ConvertFrom-Json
if(@($RuntimeManifest.files.PSObject.Properties).Count -ne 19 -or $RuntimeManifest.missing_dependencies.Count -ne 0){throw 'Expected exact 19 DLL closure'}

function Need-Tool([string]$Name) { $t=Get-Command $Name -ErrorAction SilentlyContinue; if (!$t) { throw "$Name is missing; install official LLVM/VS tools with separate approval." }; return $t.Source }
# Require x64 Native Tools prompt (no silent acceptance or SDK provisioning).
if (!$env:VCToolsInstallDir -or !$env:WindowsSdkDir -or !$env:WindowsSDKVersion) { throw 'Open x64 Native Tools Command Prompt for VS, then PowerShell; MSVC/SDK must already be installed.' }
$crt = Join-Path $env:VCToolsInstallDir 'lib\x64'
$sdkver = $env:WindowsSDKVersion.TrimEnd('\','/')
$um = Join-Path $env:WindowsSdkDir "Lib\$sdkver\um\x64"
$ucrt = Join-Path $env:WindowsSdkDir "Lib\$sdkver\ucrt\x64"
foreach($file in @((Join-Path $crt 'vcruntime.lib'),(Join-Path $crt 'msvcrt.lib'),(Join-Path $crt 'legacy_stdio_definitions.lib'),(Join-Path $um 'kernel32.lib'),(Join-Path $um 'synchronization.lib'),(Join-Path $um 'bcrypt.lib'),(Join-Path $ucrt 'ucrt.lib'))) { if (!(Test-Path -LiteralPath $file)) { throw "Required MSVC/SDK library missing: $file" } }
if (!$LlvmBin) {
  $existing = Get-Command clang.exe -ErrorAction SilentlyContinue
  if ($existing) { $LlvmBin=Split-Path $existing.Source }
  else { $LlvmBin=Join-Path $env:ProgramFiles 'LLVM\bin' }
}
if (!(Test-Path (Join-Path $LlvmBin 'clang.exe')) -or !(Test-Path (Join-Path $LlvmBin 'lld-link.exe'))) { throw 'LLVM clang.exe + lld-link.exe unavailable. Official LLVM 16+ required.' }
$env:PATH="$LlvmBin;$env:PATH"
$env:BLOOD_CC=Need-Tool clang.exe
$Version = (& $env:BLOOD_CC --version | Select-Object -First 1)
Write-Host "Compiler: $Version"
if (Test-Path -LiteralPath $WorkRoot) { throw 'Use a new empty/nonexistent WorkRoot to avoid overwriting anything.' }
New-Item -ItemType Directory -Path $WorkRoot | Out-Null
$WorkRoot = (Resolve-Path -LiteralPath $WorkRoot).Path
$Downloads=Join-Path $WorkRoot 'downloads';$App=Join-Path $WorkRoot 'Bloodvi';$Tool=Join-Path $WorkRoot 'tool'
New-Item -ItemType Directory -Path $Downloads,$App,$Tool | Out-Null
foreach($name in 'main.blood','native.c','resume.blood','locale.blood','package.blood','ui_primitives.c','ui_primitives.h','README.md','mpv-win64.def','WINDOWS-CANDIDATE.md') { Copy-Item -LiteralPath (Join-Path $Source $name) -Destination $App }
foreach($name in 'assets','legal','tests') { Copy-Item -LiteralPath (Join-Path $Source $name) -Destination $App -Recurse }
function Fetch-Zip([string]$Name,[string]$Url,[string]$Sha,[string]$Provided='') {
  $dest=Join-Path $Downloads $Name
  if(!$Provided -and $DependencyCache){$candidate=Join-Path $DependencyCache $Name;if(Test-Path -LiteralPath $candidate){$Provided=$candidate}}
  if($Provided){Copy-Item -LiteralPath $Provided -Destination $dest}else{Invoke-WebRequest -UseBasicParsing -Uri $Url -OutFile $dest}
  $actual=(Get-FileHash -LiteralPath $dest -Algorithm SHA256).Hash.ToLowerInvariant()
  if($actual -ne $Sha){throw "SHA256 mismatch: $Name"}
  return $dest
}
$B=Fetch-Zip 'blood-0.0.28-windows-x86_64.zip' 'https://github.com/anomalyco/blood/releases/download/v0.0.28/blood-0.0.28-windows-x86_64.zip' '096ab95093b94792736121437f43f5eed7a240d14030196c126db79dd1f6aa0b' $BloodZip
$S=Fetch-Zip 'SDL2-devel-2.32.4-VC.zip' 'https://github.com/libsdl-org/SDL/releases/download/release-2.32.4/SDL2-devel-2.32.4-VC.zip' '28681dbef9c31a2bb4af6cbda90fdabc27c7415d65b9393da83d5abd12c4a265'
$T=Fetch-Zip 'SDL2_ttf-devel-2.24.0-VC.zip' 'https://github.com/libsdl-org/SDL_ttf/releases/download/release-2.24.0/SDL2_ttf-devel-2.24.0-VC.zip' '2dea8ea01e04756ead27e196a681034ed71342562a75b512ea279fcdfde83307'
$M=Fetch-Zip 'libmpv-v0.42.0-x86_64-w64-mingw32-lgpl.zip' 'https://github.com/mpv-player/mpv/releases/download/v0.42.0/libmpv-v0.42.0-x86_64-w64-mingw32-lgpl.zip' '8e5f77430efc53ef175804ba6618527e3af0448a0dcabf04d3cc72659d1a6fce'
Expand-Archive -LiteralPath $B -DestinationPath (Join-Path $Tool 'blood')
Expand-Archive -LiteralPath $S -DestinationPath (Join-Path $Tool 'sdl')
Expand-Archive -LiteralPath $T -DestinationPath (Join-Path $Tool 'ttf')
Expand-Archive -LiteralPath $M -DestinationPath (Join-Path $Tool 'mpv')
$blood = Get-ChildItem (Join-Path $Tool 'blood') -Filter 'blood.exe' -File -Recurse | Where-Object { $_.Directory.Name -eq 'bin' } | Select-Object -First 1
if(!$blood){throw 'Pinned archive lacks expected bin/blood.exe'}
$BloodExe=$blood.FullName
$env:PATH="$($blood.Directory.FullName);$env:PATH";$env:BLOOD_OFFLINE='1';$env:BLOOD_TOOLCHAIN='local';$env:BLOOD_CPU='x86-64'
if((& $BloodExe --version) -notmatch '^blood 0\.0\.28 '){throw 'Unexpected compiler version.'}
$Vendor=Join-Path $App 'vendor';$Inc=Join-Path $Vendor 'include';$Lib=Join-Path $Vendor 'lib'
New-Item -ItemType Directory -Path (Join-Path $Inc 'SDL2'),(Join-Path $Inc 'mpv'),$Lib | Out-Null
$sdl=Join-Path $Tool 'sdl\SDL2-2.32.4';$ttf=Join-Path $Tool 'ttf\SDL2_ttf-2.24.0';$mpv=Join-Path $Tool 'mpv'
Copy-Item "$sdl\include\*.h" (Join-Path $Inc 'SDL2')
Copy-Item "$ttf\include\SDL_ttf.h" (Join-Path $Inc 'SDL2')
Copy-Item "$mpv\include\mpv\*.h" (Join-Path $Inc 'mpv')
Copy-Item "$sdl\lib\x64\SDL2.lib","$ttf\lib\x64\SDL2_ttf.lib" $Lib
# Official development archives above supply headers/import libraries ONLY.
# Runtime DLLs come solely from exact independently compiled and native-tested Full19 package.
foreach($entry in $RuntimeManifest.files.PSObject.Properties){
  $name=$entry.Name;$item=$entry.Value
  if($name -notmatch '^[A-Za-z0-9+_.-]+\.dll$'){throw "Invalid runtime filename: $name"}
  $src=Join-Path $RuntimeRoot $name
  if(!(Test-Path -LiteralPath $src -PathType Leaf)){throw "Missing runtime DLL: $name"}
  $actual=Get-Item -LiteralPath $src
  if(($actual.Attributes -band [IO.FileAttributes]::ReparsePoint) -or $actual.Length -ne [long]$item.size -or (Get-FileHash -LiteralPath $src -Algorithm SHA256).Hash.ToLowerInvariant() -ne $item.sha256){throw "Runtime hash/size mismatch: $name"}
  Copy-Item -LiteralPath $src -Destination (Join-Path $App $actual.Name)
}
if((Get-FileHash "$App\mpv-win64.def" -Algorithm SHA256).Hash.ToLowerInvariant() -ne '7f570eadad4b40a4eca1dfb5674c78f927b8a1df36681e98dd6670554e38e1ff'){throw 'mpv export definition hash mismatch'}
# .def extracted from exact official DLL export list; native COFF import file, not a surrogate implementation.
& (Join-Path $LlvmBin 'lld-link.exe') /lib "/def:$App\mpv-win64.def" /machine:x64 "/out:$Lib\mpv.lib"
if($LASTEXITCODE -ne 0){throw 'Could not create MSVC import library'}
# This is a local source build directory, not the distribution payload. Use exact Full19 notices, source archives and owner-approved application license separately when packaging. Official development archive DLLs are never copied.
Push-Location $App
try {
 & $BloodExe check;if($LASTEXITCODE -ne 0){throw 'Blood check failed'}
 & $BloodExe lint;if($LASTEXITCODE -ne 0){throw 'Blood lint failed'}
 & $BloodExe build --target windows-x64 --emit exe -o bloodvi.exe
 if($LASTEXITCODE -ne 0 -or !(Test-Path '.\bloodvi.exe')){throw 'Native Windows build failed'}
 # Verify Windows native entry point on original synthetic local test media; dummy only.
 $env:SDL_VIDEODRIVER='dummy';$env:SDL_AUDIODRIVER='dummy'
 & .\bloodvi.exe --verify (Join-Path $App 'tests\motion-study.mp4') (Join-Path $App 'windows-verify.bmp')
 if($LASTEXITCODE -ne 0 -or !(Test-Path '.\windows-verify.bmp')){throw 'Native Windows SDL smoke failed'}
 Remove-Item Env:SDL_VIDEODRIVER -ErrorAction SilentlyContinue;Remove-Item Env:SDL_AUDIODRIVER -ErrorAction SilentlyContinue
 Get-FileHash .\bloodvi.exe,.\SDL2.dll,.\SDL2_ttf.dll,.\libmpv-2.dll -Algorithm SHA256 | Format-Table -AutoSize
 Write-Host "Local Full19 source build and dummy decode smoke completed: $App\bloodvi.exe"
} finally {Pop-Location}
