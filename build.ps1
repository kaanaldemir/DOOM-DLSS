$ErrorActionPreference='Stop'
Push-Location $PSScriptRoot
$originalPath=$env:PATH
try {
$tools=if($env:DOOM_DLSS_TOOLS){(Resolve-Path -LiteralPath $env:DOOM_DLSS_TOOLS).Path}else{(Resolve-Path ..\work).Path}
$null=New-Item -ItemType Directory -Force -Path out
$bin="$tools\w64devkit\bin"
$env:PATH="$bin;$env:PATH"
$gcc="$bin\g++.exe"
$options=@('-std=c++20','-O2','-static','-s','-Wl,--no-insert-timestamp',"-I$tools\vulkan-headers\include","-I$tools\dlss-sdk\include","-I$tools\streamline-2.14.16\include")
& $gcc @options tests\frames.cpp -o out\frames.exe
if($LASTEXITCODE){throw 'Test compile failed'}
& .\out\frames.exe
if($LASTEXITCODE){throw 'Frame tests failed'}
& $gcc @options tests\lifetime.cpp -o out\lifetime.exe
if($LASTEXITCODE){throw 'Lifetime test compile failed'}
& .\out\lifetime.exe
if($LASTEXITCODE){throw 'Lifetime tests failed'}
$glsl="$tools\glslang-x64\bin\glslang.exe"
foreach ($pair in @(@('display-tiles.comp','display-tiles.spv'),@('doom-dlaa-motion.comp','motion-sr.spv','-DSR_ONLY=1'),@('doom-dlaa-color-and-velocity.frag','doom-dlaa-color-and-velocity.spv'),@('doom-dlaa-motion.comp','doom-dlaa-motion.spv'),@('doom-quality-final.comp','doom-quality-final.comp.spv'),@('doom-quality-final.frag','doom-quality-final.spv'),@('doom-quality-final.comp','doom-fg-display-inputs.comp.spv','-DFG_DISPLAY_INPUTS=1'))) {
   $extra=@()
   if($pair.Length -eq 3){$extra=@($pair[2])}
   & $glsl -V -Os @extra "shaders\$($pair[0])" -o "out\$($pair[1])"
   if($LASTEXITCODE){throw 'Shader compile failed'}
}
& $glsl -V -Os -S comp -DTEMPORAL_COMPUTE=1 shaders\doom-dlaa-color-and-velocity.frag -o out\temporal.comp.spv
if($LASTEXITCODE){throw 'Compute temporal shader compile failed'}
& $glsl -V -Os -S frag -DFG_FRAGMENT=1 -DFG_DISPLAY_INPUTS=1 shaders\doom-quality-final.comp -o out\doom-fg-display-inputs.frag.spv
if($LASTEXITCODE){throw 'Graphics compositor compile failed'}
& "$bin\windres.exe" -i packaging\shaders.rc -O coff -o out\shaders.o
if($LASTEXITCODE){throw 'Embedding shaders failed'}
$options+=@('-DDOOM_DROPIN','out\shaders.o')
$dll='out\dropin.dll'
& $gcc @options -shared src\adapter.cpp src\doom-native-taa-probe.def -o $dll -luser32 -ladvapi32
if($LASTEXITCODE){throw 'DLL build failed'}
Get-FileHash $dll | Format-List Hash
} finally {
    $env:PATH=$originalPath
    Pop-Location
}
