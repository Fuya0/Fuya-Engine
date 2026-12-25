param([string]$Executable,[string[]]$Scenes=@('temple','editor','river','sun','demo','sweep'))
$ErrorActionPreference='Stop'
$root=Split-Path -Parent $PSScriptRoot
if(-not $Executable){$Executable=Join-Path $root '.codex\bin\FuyaEngine.exe'}
$exe=(Resolve-Path -LiteralPath $Executable).Path
$dir=Join-Path $root '.codex\qa'
[void][IO.Directory]::CreateDirectory($dir)
foreach ($scene in $Scenes) {
    $flags=@('--smoke')
    $target=$exe
    if($scene -notin @('demo','sweep')) { $target=Join-Path (Split-Path -Parent $exe) 'FuyaTemple.exe' }
    if($scene -notin @('demo','temple')) { $flags += "--$scene" }
    $start=[datetime]::UtcNow
    $err=Join-Path $dir "$scene.err"
    $p=Start-Process -FilePath $target -WorkingDirectory $root -ArgumentList $flags -WindowStyle Hidden -PassThru -RedirectStandardError $err
    if(-not $p.WaitForExit(45000)){throw "Timed out testing $scene"}
    if($p.ExitCode -ne 0) {
        Get-Content -LiteralPath $err
        throw "Scene $scene returned $($p.ExitCode)"
    }
    $shot=Get-Item -LiteralPath (Join-Path $dir "$scene.png")
    if ($shot.LastWriteTimeUtc -lt $start -or $shot.Length -lt 1024){throw "No fresh capture for $scene"}
    "Passed $scene  $($shot.FullName)"
}
