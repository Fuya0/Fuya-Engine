$ErrorActionPreference='Stop'
$root=Split-Path -Parent $PSScriptRoot
$source=Get-Content -LiteralPath (Join-Path $root 'CMakeLists.txt') -Raw
if($source -notmatch 'project\(FuyaEngine\s+VERSION\s+(\d+\.\d+\.\d+)'){throw 'Missing engine version'}
$version=$Matches[1]
$bin=Join-Path $root ".codex\bin-$version"
$out=Join-Path $root ".codex\artifacts\$version"
[void][IO.Directory]::CreateDirectory($out)
& (Join-Path $PSScriptRoot 'build.ps1') -Acceptance
& (Join-Path $PSScriptRoot 'smoke.ps1') -Scenes studio,temple,editor,river,sun,demo,sweep
$files=@('FuyaEngine.exe','FuyaPlayer.exe','FuyaLab.exe','FuyaTemple.exe','LUA-LICENSE.txt','CGLTF-LICENSE.txt','UFBX-LICENSE.txt','JSON-LICENSE.txt','RP3D-LICENSE.txt','IMGUI-LICENSE.txt','SDL3.dll','SDL3-LICENSE.txt','assets') | ForEach-Object {
    if($_ -eq 'FuyaPlayer.exe'){Join-Path $root ".codex\player-$version\$_"}else{Join-Path $bin $_}
}
$files+=Join-Path $root 'README.md'
$version=(Get-Item -LiteralPath $files[0]).VersionInfo.ProductVersion -replace '\.0$',''
$name="Fuya-Engine-$version-win64.zip"
$zip=Join-Path $out $name
Compress-Archive -LiteralPath $files -DestinationPath $zip -Force
$sample=Join-Path $out 'Summit.exe'
Copy-Item -LiteralPath (Join-Path $root '.codex\qa\Summit.exe') -Destination $sample -Force
$artifacts=@($zip,$sample)
if(Test-Path -LiteralPath (Join-Path $bin 'assets\gallery\fort.glb')){
    $courtSource=Join-Path $root '.codex\build\.codex\qa\gallery\solo\Court.exe'
    $court=Join-Path $out 'Court.exe'
    $credits=Join-Path $out 'CREDITS.txt'
    Copy-Item -LiteralPath $courtSource -Destination $court -Force
    Copy-Item -LiteralPath (Join-Path $bin 'assets\gallery\CREDITS.txt') -Destination $credits -Force
    $artifacts+=@($court,$credits)
}
$checks=foreach($artifact in $artifacts){
    $sha=(Get-FileHash -LiteralPath $artifact -Algorithm SHA256).Hash.ToLowerInvariant()
    "$sha  $(Split-Path -Leaf $artifact)"
}
Set-Content -LiteralPath (Join-Path $out 'SHA256SUMS.txt') -Value $checks -Encoding ASCII
$checks
