param([string]$Executable,[string[]]$Scenes=@('studio','temple','editor','river','sun','demo','sweep'))
$ErrorActionPreference='Stop'
$root=Split-Path -Parent $PSScriptRoot
if(-not $Executable){$Executable=Join-Path $root '.codex\bin-2.0.1\FuyaEngine.exe'}
$exe=(Resolve-Path -LiteralPath $Executable).Path
$dir=Join-Path $root '.codex\qa'
[void][IO.Directory]::CreateDirectory($dir)
foreach ($scene in $Scenes) {
    $flags=@('--smoke')
    $target=$exe
    if($scene -in @('demo','sweep')) { $target=Join-Path (Split-Path -Parent $exe) 'FuyaLab.exe' }
    if($scene -notin @('demo','sweep','studio')) { $target=Join-Path (Split-Path -Parent $exe) 'FuyaTemple.exe' }
    if($scene -notin @('demo','temple','studio')) { $flags += "--$scene" }
    $start=[datetime]::UtcNow
    $err=Join-Path $dir "$scene.err"
    $p=Start-Process -FilePath $target -WorkingDirectory $root -ArgumentList $flags -WindowStyle Hidden -PassThru -RedirectStandardError $err
    if(-not $p.WaitForExit(180000)){throw "Timed out testing $scene"}
    if($p.ExitCode -ne 0) {
        Get-Content -LiteralPath $err
        throw "Scene $scene returned $($p.ExitCode)"
    }
    $shot=Get-Item -LiteralPath (Join-Path $dir "$scene.png")
    if ($shot.LastWriteTimeUtc -lt $start -or $shot.Length -lt 1024){throw "No fresh capture for $scene"}
    "Passed $scene  $($shot.FullName)"
}

if('studio' -in $Scenes){
    foreach($game in @('FromBlank','StarRun','Startide','Reactor','Blank3D','Skyway','Arena','Ruins','Vale','Dawn','Mist','Horizon','Tides','Wilds','Frost','Summit')){
        $isolated=Join-Path $dir ("solo-"+[guid]::NewGuid().ToString('N'))
        [void][IO.Directory]::CreateDirectory($isolated)
        $target=Join-Path $isolated "$game.exe"
        Copy-Item -LiteralPath (Join-Path $dir "$game.exe") -Destination $target
        if(@(Get-ChildItem -LiteralPath $isolated -Force).Count -ne 1){throw 'Expected a single executable'}
        $qa=Join-Path $isolated '.codex\qa'
        [void][IO.Directory]::CreateDirectory($qa)
        $flag=if($game -in @('Mist','Horizon','Tides','Wilds','Frost','Summit')){'--smoke-mist'}elseif($game -eq 'Dawn'){'--smoke-dawn'}elseif($game -eq 'Vale'){'--smoke-valley'}elseif($game -eq 'Ruins'){'--smoke-ruins'}elseif($game -eq 'Arena'){'--smoke-arena'}elseif($game -eq 'Blank3D'){'--smoke-blank3d'}elseif($game -eq 'Skyway'){'--smoke-sky'}elseif($game -eq 'Reactor'){'--smoke-reactor'}elseif($game -eq 'Startide'){'--smoke-flow'}else{'--smoke'}
        $p=Start-Process -FilePath $target -WorkingDirectory $isolated -WindowStyle Hidden -ArgumentList $flag -PassThru -RedirectStandardError (Join-Path $dir "$game.err")
        if(-not $p.WaitForExit(260000)){throw "Timeout $game"}
        $shot=Join-Path $qa 'player.png'
        if($game -in @('Mist','Horizon','Tides','Wilds','Frost','Summit')){
            Get-Content -LiteralPath (Join-Path $dir "$game.err")
            if($p.ExitCode -ne 0){throw 'Open world route failed'}
            $resume=Start-Process -FilePath $target -WorkingDirectory $isolated -WindowStyle Hidden -ArgumentList '--resume-mist' -PassThru -RedirectStandardError (Join-Path $dir "$game-resume.err")
            if(-not $resume.WaitForExit(85000) -or $resume.ExitCode -ne 0){throw 'Exploration restore failed'}
            foreach($screen in @('title11','intro11','atlas11','meadow11','lake11','boss11','harbor11','resume11')){
                $capture=Get-Item -LiteralPath (Join-Path $qa "$screen.png")
                if($capture.Length -lt 1024){throw "Missing expedition frame $screen"}
                $name=if($game -eq 'Horizon'){$screen.Replace('11','12')}elseif($game -eq 'Tides'){$screen.Replace('11','13')}elseif($game -eq 'Wilds'){$screen.Replace('11','14')}elseif($game -eq 'Frost'){$screen.Replace('11','15')}elseif($game -eq 'Summit'){$screen.Replace('11','20')}else{$screen}
                Copy-Item -LiteralPath $capture.FullName -Destination (Join-Path $dir "$name.png") -Force
            }
            if($game -in @('Wilds','Frost','Summit')){
                $suffix=if($game -eq 'Wilds'){'14'}elseif($game -eq 'Frost'){'15'}else{'20'}
                foreach($name in @("pass$suffix","edge$suffix")){
                    $capture=Get-Item -LiteralPath (Join-Path $qa "$name.png")
                    if($capture.Length -lt 1024){throw "Missing boundary capture $name"}
                    Copy-Item -LiteralPath $capture.FullName -Destination (Join-Path $dir "$name.png") -Force
                }
            }
            $shot=Join-Path $qa 'harbor11.png'
        }
        if($game -eq 'Dawn'){
            if($p.ExitCode -ne 0){Get-Content -LiteralPath (Join-Path $dir "$game.err");throw 'Story run failed'}
            $resume=Start-Process -FilePath $target -WorkingDirectory $isolated -WindowStyle Hidden -ArgumentList '--smoke-resume' -PassThru -RedirectStandardError (Join-Path $dir 'resume10.err')
            if(-not $resume.WaitForExit(60000) -or $resume.ExitCode -ne 0){throw 'Journey restore failed'}
            foreach($screen in @('dawn1','dawn2','dawn3','dawn4','dawn6','field10','sunset10','boss10','fight10','resume10')){
                $capture=Get-Item -LiteralPath (Join-Path $qa "$screen.png")
                if($capture.Length -lt 1024){throw "Missing story frame $screen"}
                Copy-Item -LiteralPath $capture.FullName -Destination (Join-Path $dir "$screen.png") -Force
            }
            $shot=Join-Path $qa 'boss10.png'
        }
        if($game -eq 'Vale'){
            foreach($screen in @('vale1','vale2','vale3','vale4','fight9')){
                $capture=Get-Item -LiteralPath (Join-Path $qa "$screen.png")
                if($capture.Length -lt 1024){throw "Missing valley frame $screen"}
                Copy-Item -LiteralPath $capture.FullName -Destination (Join-Path $dir "$screen.png") -Force
            }
            $shot=Join-Path $qa 'vale2.png'
        }
        if($game -eq 'Ruins'){
            foreach($screen in @('ruins1','ruins2','ruins3','ruins4','fight8')){
                $capture=Get-Item -LiteralPath (Join-Path $qa "$screen.png")
                if($capture.Length -lt 1024){throw "Missing adventure frame $screen"}
                Copy-Item -LiteralPath $capture.FullName -Destination (Join-Path $dir "$screen.png") -Force
            }
            $shot=Join-Path $qa 'ruins2.png'
        }
        if($game -eq 'Skyway'){
            foreach($index in 1..5){
                $capture=Get-Item -LiteralPath (Join-Path $qa "sky$index.png")
                if($capture.Length -lt 1024){throw "Missing Skyway frame $index"}
                Copy-Item -LiteralPath $capture.FullName -Destination (Join-Path $dir "sky$index.png") -Force
            }
            $shot=Join-Path $qa 'sky2.png'
        }
        if($game -eq 'Reactor'){
            foreach($screen in @('aim','blast','second','complete')){
                $capture=Get-Item -LiteralPath (Join-Path $qa "$screen.png")
                if($capture.Length -lt 1024){throw "Missing physics frame $screen"}
                Copy-Item -LiteralPath $capture.FullName -Destination (Join-Path $dir "$screen.png") -Force
            }
            $shot=Join-Path $qa 'aim.png'
        }
        if($game -eq 'Startide'){
            foreach($index in 1..4){
                $capture=Get-Item -LiteralPath (Join-Path $qa "flow$index.png")
                if($capture.Length -lt 1024){throw "Missing campaign frame $index"}
                Copy-Item -LiteralPath $capture.FullName -Destination (Join-Path $dir "flow$index.png") -Force
            }
            $shot=Join-Path $qa 'flow1.png'
        }
        if($p.ExitCode -ne 0 -or -not (Test-Path -LiteralPath $shot)){throw "Standalone player failed $game"}
        Copy-Item -LiteralPath $shot -Destination (Join-Path $dir "$game.png") -Force
        "Passed standalone $game"
    }
}
