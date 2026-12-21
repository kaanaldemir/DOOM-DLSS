$ErrorActionPreference='Stop'
$root=(Resolve-Path "$PSScriptRoot\..").Path
$outputs="$root\out"
$runtime="$root\runtime"
& "$root\build.ps1"
if(!$?){throw 'Build failed'}
Add-Type -AssemblyName System.IO.Compression.FileSystem
$members=[ordered]@{'Mods/dlss/settings.ini'="$root\packaging\settings.ini";'XINPUT1_4.dll'="$root\out\dropin.dll"}
foreach($file in 'nvngx_dlss.dll','nvngx_dlssg.dll','sl.common.dll','sl.dlss_g.dll','sl.interposer.dll','sl.pcl.dll','sl.reflex.dll'){
    $path=Join-Path $runtime $file
    $signature=Get-AuthenticodeSignature -LiteralPath $path
    if($signature.Status -ne 'Valid' -or $signature.SignerCertificate.Subject -notmatch 'NVIDIA'){throw "Check signature of $file"}
    $members["Mods/dlss/streamline/$file"]=$path
}
$helper="$root\packaging\unlocker"
if ((Get-FileHash -LiteralPath "$runtime\MFGUnlocker.dll").Hash -ne 'AE31D1D40AD47C017E7A61C94B40EE828475EBC544BF4A84711C70B7FA46DB7C'){
    throw 'Unexpected MFG Unlocker binary'
}
$members["Mods/dlss/unlocker/MFGUnlocker.dll"]="$runtime\MFGUnlocker.dll"
foreach($file in 'LICENSE.txt','README.txt'){
    $members["Mods/dlss/unlocker/$file"]="$helper\$file"
}
$zip="$outputs\DOOM-DLSS-local.zip"
$tmp="$zip.$([guid]::NewGuid()).tmp"
$archive=[IO.Compression.ZipFile]::Open($tmp,'Create')
try{
    foreach($item in $members.GetEnumerator()){
        [void][IO.Compression.ZipFileExtensions]::CreateEntryFromFile($archive,$item.Value,$item.Key)
    }
}finally{$archive.Dispose()}
Move-Item -LiteralPath $tmp -Destination $zip -Force
Get-FileHash -LiteralPath $zip | Format-List Path,Hash
