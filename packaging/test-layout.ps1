$ErrorActionPreference='Stop'
Add-Type -AssemblyName System.IO.Compression.FileSystem
$zip=(Resolve-Path "$PSScriptRoot\..\out\DOOM-DLSS-local.zip").Path
$expected=@('Mods/dlss/settings.ini','XINPUT1_4.dll','Mods/dlss/unlocker/MFGUnlocker.dll','Mods/dlss/unlocker/LICENSE.txt','Mods/dlss/unlocker/README.txt')
$expected+=foreach($dll in 'nvngx_dlss.dll','nvngx_dlssg.dll','sl.interposer.dll','sl.common.dll','sl.dlss_g.dll','sl.pcl.dll','sl.reflex.dll'){
    "Mods/dlss/streamline/$dll"
}
$archive=[IO.Compression.ZipFile]::OpenRead($zip)
try{
    if(Compare-Object -CaseSensitive $expected @($archive.Entries.FullName)){throw 'Unexpected archive layout'}
}finally{$archive.Dispose()}
$workspace=(Resolve-Path "$PSScriptRoot\..\out").Path
$scratch=Join-Path $workspace ('layout-'+[guid]::NewGuid())
$null=New-Item -ItemType Directory -Path "$scratch\Mods\other"
Set-Content -LiteralPath "$scratch\Mods\other\test.txt" -Value 'other mod'
Expand-Archive -LiteralPath $zip -DestinationPath $scratch
$ini="$scratch\Mods\dlss\settings.ini"
if((Get-FileHash $ini).Hash -ne (Get-FileHash "$PSScriptRoot\settings.ini").Hash){throw 'Wrong packaged defaults'}
Set-Content -LiteralPath $ini -Value "[General]`r`nEnabled=0`r`n; keep this comment"
$before=(Get-FileHash -LiteralPath $ini).Hash
# Simulate "skip settings.ini" in the archive tool when upgrading.
$archive=[IO.Compression.ZipFile]::OpenRead($zip)
try{
    foreach($item in $archive.Entries){
        if($item.FullName -ne 'Mods/dlss/settings.ini'){
            [IO.Compression.ZipFileExtensions]::ExtractToFile($item,(Join-Path $scratch $item.FullName),$true)
        }
    }
}finally{$archive.Dispose()}
if((Get-FileHash -LiteralPath $ini).Hash -ne $before){throw 'INI overwritten'}
if((Get-FileHash -LiteralPath "$scratch\XINPUT1_4.dll").Hash -ne (Get-FileHash "$PSScriptRoot\..\out\dropin.dll").Hash){throw 'Wrong build'}
$target=(Resolve-Path "$scratch\Mods\dlss").Path
if($target -ne "$scratch\Mods\dlss" -or !$target.StartsWith("$workspace\layout-")){throw 'Unexpected test path'}
Remove-Item -LiteralPath "$scratch\XINPUT1_4.dll"
Remove-Item -LiteralPath $target -Recurse -Force
if((Get-Content -LiteralPath "$scratch\Mods\other\test.txt") -ne 'other mod'){throw 'Other mod modified'}
Remove-Item -LiteralPath "$scratch\Mods\other\test.txt"
foreach($dir in "$scratch\Mods\other","$scratch\Mods",$scratch){[IO.Directory]::Delete($dir,$false)}
'PASS packaged defaults, existing INI preserved when skipped, scoped removal, neighboring mod preserved'
