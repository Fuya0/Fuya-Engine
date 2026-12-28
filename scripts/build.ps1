param([switch]$SkipTests,[switch]$CoreOnly)
$ErrorActionPreference='Stop'
$root=Split-Path -Parent $PSScriptRoot
$work=Join-Path $root '.codex'
$build=Join-Path $work 'build'
[void][IO.Directory]::CreateDirectory((Join-Path $work 'tmp'))
$oldTemp=$env:TEMP
$oldTmp=$env:TMP
$env:TMP=$env:TEMP=Join-Path $work 'tmp'
try {
    $cmake=(Get-Command cmake.exe -ErrorAction SilentlyContinue).Source
    if(-not $cmake) {
        $finder=Join-Path ([Environment]::GetFolderPath('ProgramFilesX86')) 'Microsoft Visual Studio\Installer\vswhere.exe'
        $vs=& $finder -latest -products '*' -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath
        $cmake=Join-Path $vs 'Common7\IDE\CommonExtensions\Microsoft\CMake\CMake\bin\cmake.exe'
    }
    $ctest=Join-Path (Split-Path -Parent $cmake) 'ctest.exe'
    $desktop='ON'
    if ($CoreOnly) { $desktop='OFF' } else {
        $deps=Join-Path $work 'deps'
        [void][IO.Directory]::CreateDirectory($deps)
        $libraries=@(
            @('reactphysics3d','DanielChappuis/reactphysics3d','0.10.2','04B582249C57121618D9A821DE9371324E796C095307FB3C7B274B2C6319B21D','CMakeLists.txt'),
            @('cgltf','jkuhlmann/cgltf','1.15','A2F5F6DB978FD269A107E9284F4A7BAC5D1132CD7CC5E6464E60C8AFF81001D1','cgltf.h')
        )
        foreach($lib in $libraries){
            $name,$repo,$ver,$hash,$required=$lib
            $archive=Join-Path $deps "$name-v$ver.zip"
            if(-not (Test-Path -LiteralPath $archive)){
                Invoke-WebRequest -UseBasicParsing -Uri "https://codeload.github.com/$repo/zip/refs/tags/v$ver" -OutFile $archive
            }
            if((Get-FileHash -LiteralPath $archive -Algorithm SHA256).Hash -ne $hash){throw "$name checksum mismatch"}
            if(-not (Test-Path -LiteralPath (Join-Path $deps "$name-$ver/$required"))){
                tar.exe -xf $archive -C $deps
                if($LASTEXITCODE){throw "$name extraction failed"}
            }
        }
        $ui=Join-Path $deps 'imgui-1.92.5-docking.zip'
        if(-not (Test-Path -LiteralPath $ui)) {
            Invoke-WebRequest -UseBasicParsing -Uri 'https://codeload.github.com/ocornut/imgui/zip/refs/tags/v1.92.5-docking' -OutFile $ui
        }
        if((Get-FileHash -LiteralPath $ui -Algorithm SHA256).Hash -ne 'c893a95aa68e8e7380ca7868adfb2b19c45b9c6e6777a3bdd945c945972c2264'){throw 'ImGui checksum mismatch'}
        if(-not (Test-Path -LiteralPath (Join-Path $deps 'imgui-1.92.5-docking\imgui.h'))){
            tar.exe -xf $ui -C $deps
            if($LASTEXITCODE){throw 'ImGui extraction failed'}
        }
        $luaPath=Join-Path $deps 'lua-5.4.8.tar.gz'
        if(-not (Test-Path -LiteralPath $luaPath)){
           Invoke-WebRequest -UseBasicParsing -Uri 'https://www.lua.org/ftp/lua-5.4.8.tar.gz' -OutFile $luaPath
        }
        if((Get-FileHash -LiteralPath $luaPath -Algorithm SHA256).Hash -ne '4f18ddae154e793e46eeab727c59ef1c0c0c2b744e7b94219710d76f530629ae'){throw 'Lua checksum mismatch'}
        if (-not (Test-Path -LiteralPath (Join-Path $deps 'lua-5.4.8\src\lua.h'))) {
            tar.exe -xzf $luaPath -C $deps
            if ($LASTEXITCODE){throw 'Lua extraction failed'}
        }
        $zip=Join-Path $deps 'SDL3-devel-3.4.22-VC.zip'
        if(-not (Test-Path -LiteralPath $zip)) {
            Invoke-WebRequest -UseBasicParsing -Uri 'https://github.com/libsdl-org/SDL/releases/download/release-3.4.22/SDL3-devel-3.4.22-VC.zip' -OutFile $zip
        }
        $expected='8e2abf2c6a0d91593b1cc9af6da5368f916da7fc8defae1bb1921247ba30954b'
        if((Get-FileHash -LiteralPath $zip -Algorithm SHA256).Hash -ne $expected){throw 'SDL download checksum mismatch'}
        if(-not (Test-Path -LiteralPath (Join-Path $deps 'SDL3-3.4.22\cmake\SDL3Config.cmake'))) {
            Expand-Archive -LiteralPath $zip -DestinationPath $deps -Force
        }
    }
    & $cmake -S $root -B $build -G 'Visual Studio 17 2022' -A x64 "-DFUYA_DESKTOP=$desktop" -DBUILD_TESTING=ON
    if ($LASTEXITCODE) { throw 'Configuration failed' }
    & $cmake --build $build --config Release --parallel 4
    if ($LASTEXITCODE) { throw 'Compilation failed' }
    if (-not $SkipTests) {
        & $ctest --test-dir $build -C Release --output-on-failure
        if ($LASTEXITCODE) { throw 'Regression tests failed' }
    }
    if(-not $CoreOnly){
        & $cmake --install $build --config Release --prefix (Join-Path $work 'bin-2.0.1')
        if ($LASTEXITCODE){ throw 'Packaging failed' }
    }
} finally {
    $env:TEMP=$oldTemp
    $env:TMP=$oldTmp
}
