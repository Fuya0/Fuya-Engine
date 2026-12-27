$ErrorActionPreference='Stop'
$root=Split-Path -Parent $PSScriptRoot
$bin=Join-Path $root '.codex\bin-1.2'
$out=Join-Path $root '.codex\artifacts\1.2.0'
[void][IO.Directory]::CreateDirectory($out)
& (Join-Path $PSScriptRoot 'build.ps1')
& (Join-Path $PSScriptRoot 'smoke.ps1')
$files=@('FuyaEngine.exe','FuyaPlayer.exe','FuyaLab.exe','FuyaTemple.exe','LUA-LICENSE.txt','CGLTF-LICENSE.txt','RP3D-LICENSE.txt','IMGUI-LICENSE.txt','SDL3.dll','SDL3-LICENSE.txt','assets') | ForEach-Object { Join-Path $bin $_ }
$files+=Join-Path $root 'README.md'
$version=(Get-Item -LiteralPath $files[0]).VersionInfo.ProductVersion -replace '\.0$',''
$name="Fuya-Engine-$version-win64.zip"
$zip=Join-Path $out $name
Compress-Archive -LiteralPath $files -DestinationPath $zip -Force
$sample=Join-Path $out 'Horizon.exe'
Copy-Item -LiteralPath (Join-Path $root '.codex\qa\Horizon.exe') -Destination $sample -Force
$checks=foreach($artifact in @($zip,$sample)){
    $sha=(Get-FileHash -LiteralPath $artifact -Algorithm SHA256).Hash.ToLowerInvariant()
    "$sha  $(Split-Path -Leaf $artifact)"
}
Set-Content -LiteralPath (Join-Path $out 'SHA256SUMS.txt') -Value $checks -Encoding ASCII
$checks
