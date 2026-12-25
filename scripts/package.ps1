$ErrorActionPreference='Stop'
$root=Split-Path -Parent $PSScriptRoot
$bin=Join-Path $root '.codex\bin'
$out=Join-Path $root '.codex\artifacts'
[void][IO.Directory]::CreateDirectory($out)
& (Join-Path $PSScriptRoot 'build.ps1')
& (Join-Path $PSScriptRoot 'smoke.ps1')
$files=@('FuyaEngine.exe','FuyaTemple.exe','SDL3.dll','SDL3-LICENSE.txt','assets') | ForEach-Object { Join-Path $bin $_ }
$version=(Get-Item -LiteralPath $files[0]).VersionInfo.ProductVersion -replace '\.0$',''
$name="Fuya-Engine-$version-win64.zip"
$zip=Join-Path $out $name
Compress-Archive -LiteralPath $files -DestinationPath $zip -Force
$sha=(Get-FileHash -LiteralPath $zip -Algorithm SHA256).Hash.ToLowerInvariant()
Set-Content -LiteralPath (Join-Path $out 'SHA256SUMS.txt') -Value "$sha  $name" -Encoding ASCII
"$zip  $sha"
