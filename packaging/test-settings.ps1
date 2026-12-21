$ErrorActionPreference='Stop'
$project=(Resolve-Path "$PSScriptRoot\..").Path
$tools=if($env:DOOM_DLSS_TOOLS){(Resolve-Path -LiteralPath $env:DOOM_DLSS_TOOLS).Path}else{(Resolve-Path "$project\..\work").Path}
$sandbox=(Resolve-Path "$project\out").Path
$scratch=Join-Path $sandbox ('settings-test-'+[guid]::NewGuid())
if(Test-Path -LiteralPath $scratch){throw 'Choose a fresh settings test folder'}
Expand-Archive -LiteralPath "$project\out\DOOM-DLSS-local.zip" -DestinationPath $scratch
$ini="$scratch\Mods\dlss\settings.ini"
$exe="$scratch\settings-test.exe"
$oldPath=$env:PATH
try{
    $env:PATH="$tools\w64devkit\bin;$env:PATH"
    & "$tools\w64devkit\bin\g++.exe" -std=c++20 -O1 -static -s "-I$tools\vulkan-headers\include" "-I$tools\dlss-sdk\include" "-I$tools\streamline-2.14.16\include" "$project\tests\options.cpp" "$project\out\shaders.o" -o $exe -luser32 -ladvapi32
    if($LASTEXITCODE){throw 'Settings test build failed'}
}finally{$env:PATH=$oldPath}
function Confirm-PreviewSettings([string[]]$Lines,[string]$Expected){
    if($Lines){
        Set-Content -LiteralPath $ini -Value $Lines -Encoding Ascii
        $before=(Get-FileHash -LiteralPath $ini).Hash
    }
    $actual=& $exe
    if($LASTEXITCODE -or $actual -ne $Expected){throw "Expected $Expected, got $actual"}
    if($Lines -and (Get-FileHash -LiteralPath $ini).Hash -ne $before){throw 'User settings changed'}
    "PASS $actual"
}
$default='SR=1 FG=0 preset=10 limit=360 phases=8'
Confirm-PreviewSettings @() $default
$packagedHash=(Get-FileHash -LiteralPath $ini).Hash
Remove-Item -LiteralPath $ini
Confirm-PreviewSettings @() $default
if((Get-FileHash -LiteralPath $ini).Hash -ne $packagedHash){throw 'Generated defaults differ from ZIP'}
$generated=Get-Content -LiteralPath $ini
if($generated -notcontains 'TAAPath=0' -or ($generated -match '^\s*AsyncCompute\s*=')){throw 'Unexpected route defaults'}
if($generated -notcontains 'Multiplier=2' -or $generated -notcontains 'Unlocker=Auto'){throw 'Unexpected FG defaults'}
$on='SR=1 FG=1 preset=10 limit=360 phases=8'
foreach($n in 2..6){
    $expected=if($n -eq 2){$on}else{"Multiplier=$n $on"}
    Confirm-PreviewSettings @('[framegeneration]','enabled=1',"multiplier=$n",'unlocker=aUtO') $expected
}
Confirm-PreviewSettings @('[FrameGeneration]','Enabled=0','Multiplier=6') "Multiplier=6 $default"
Confirm-PreviewSettings @('[DLSS]','Enabled=0','[FrameGeneration]','Enabled=1','Multiplier=5') 'Multiplier=5 SR=0 FG=1 preset=10 limit=360 phases=8'
Confirm-PreviewSettings @('[FrameGeneration]','Multiplier=6','Unlocker=OFF') "Multiplier=6 NativeOnly $default"
Confirm-PreviewSettings @('[FrameGeneration]','Multiplier=7') $default
Confirm-PreviewSettings @('[FrameGeneration]','Multiplier=4foo') $default
foreach($taa in 0,1,2){
    $expected=if($taa){"TAA=$taa $default"}else{$default}
    Confirm-PreviewSettings @('[general]',"taapath=$taa") $expected
    # Obsolete keys must be ignored without rewriting the user's file.
    Confirm-PreviewSettings @('[general]',"taapath=$taa",'AsyncCompute=2') $expected
}
Confirm-PreviewSettings @('[General]','TAAPath=2foo','AsyncCompute=1') $default
Confirm-PreviewSettings @('[General]','TAAPath=1','Enabled=0') 'inactive'
if($generated -notcontains 'ReflexFPSLimit=360' -or ($generated -match '^RenderLimit=')){throw 'Unexpected limiter key in generated INI'}
if($generated -notcontains 'Mode=DLAA' -or $generated -notcontains 'Preset=J'){throw 'Unexpected DLSS defaults'}
Confirm-PreviewSettings @('[General]','ReflexFPSLimit=120') 'SR=1 FG=0 preset=10 limit=120 phases=8'
Confirm-PreviewSettings @('[General]','ReflexFPSLimit=0','RenderLimit=90','[FrameGeneration]','RenderLimit=60') 'SR=1 FG=0 preset=10 limit=0 phases=8'
Confirm-PreviewSettings @('[General]','ReflexFPSLimit=237','[FrameGeneration]','Enabled=1','Multiplier=4') 'Multiplier=4 SR=1 FG=1 preset=10 limit=237 phases=8'
Confirm-PreviewSettings @('[General]','ReflexFPSLimit=1200') 'SR=1 FG=0 preset=10 limit=1200 phases=8'
foreach($bad in '1201','120x','29'){Confirm-PreviewSettings @('[General]',"ReflexFPSLimit=$bad") 'inactive'}
Confirm-PreviewSettings @('[DLSS]','Mode=dlAa','Preset=j') $default
Confirm-PreviewSettings @('[dlss]','mode=BaLAnced') 'Balanced=2227x1253 SR=1 FG=0 preset=10 limit=360 phases=24'
Confirm-PreviewSettings @('[DLSS]','Mode=PERFORMANCE') 'Performance=1920x1080 SR=1 FG=0 preset=10 limit=360 phases=32'
foreach($u in 'Ultra Performance','uLTraPerFormance'){
    Confirm-PreviewSettings @('[dlss]',"Mode=$u") 'UltraPerformance=1280x720 SR=1 FG=0 preset=10 limit=360 phases=72'
}
Confirm-PreviewSettings @('[DLSS]','Mode=Unknown','Preset=Unknown') $default
Confirm-PreviewSettings @('[DLSS]','Enabled=0','Mode=performance') 'inactive'
foreach($s in 'auto','aUTo','AUTO'){Confirm-PreviewSettings @('[dlss]',"preset=$s") 'SR=1 FG=0 preset=0 limit=360 phases=8'}
Confirm-PreviewSettings @('[DLSS]','Mode=Quality','Preset=Auto','[General]','ReflexFPSLimit=0','[FrameGeneration]','Enabled=1','Multiplier=2') 'Quality=2560x1440 SR=1 FG=1 preset=0 limit=0 phases=18'
Confirm-PreviewSettings @('[DLSS]','Preset=j','[General]','RenderLimit=90','[FrameGeneration]','Enabled=0') 'Legacy SR=1 FG=0 preset=10 limit=90 phases=8'
Confirm-PreviewSettings @('[DLSS]','Enabled=0','[FrameGeneration]','Enabled=1') 'SR=0 FG=1 preset=10 limit=360 phases=8'
Confirm-PreviewSettings @('[DLSS]','Enabled=0','[FrameGeneration]','Enabled=0') 'inactive'
Confirm-PreviewSettings @('[General]','Enabled=0') 'inactive'
Confirm-PreviewSettings @('[FrameGeneration]','Multiplier=1','RenderLimit=120') 'Legacy SR=1 FG=0 preset=10 limit=120 phases=8'
Confirm-PreviewSettings @('[FrameGeneration]','Multiplier=2','RenderLimit=120') 'Legacy SR=1 FG=1 preset=10 limit=120 phases=8'
Confirm-PreviewSettings @('[General]','RenderLimit=0','[FrameGeneration]','Multiplier=1','RenderLimit=120','Enabled=1') 'Legacy SR=1 FG=1 preset=10 limit=0 phases=8'
Confirm-PreviewSettings @('[General]','RenderLimit=201') 'inactive'
if((Resolve-Path -LiteralPath $scratch).Path -ne $scratch -or [IO.Path]::GetDirectoryName($scratch) -ne $sandbox){throw 'Unexpected scratch directory'}
Remove-Item -LiteralPath $scratch -Recurse -Force
