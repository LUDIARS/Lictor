# Lictor (C++) をローカルで組み立てて試験する。Revisor の登録テストと手元の確認で使う。
#
# - Portus / Lorica は .github/workflows/cpp.yml の PORTUS_REF / LORICA_REF と同じ commit を、
#   手元のリポから git archive で書き出して使う (CI と同じ版。手元の checkout は触らない)。
# - コンパイラは clang-cl のみ (MSVC の cl.exe は使わない)。vcvars64 の環境で Ninja を使い、
#   C++ ランタイムは静的 (/MT)、OpenSSL も静的リンクにする。
# - 試験は時間を測る項目が混むと落ちることがあるので、ctest は 1 回だけ繰り返す (until-pass:2)。
param(
    # 既定は Lictor のリポの隣にある Portus / Lorica の checkout。
    [string]$PortusRepo = (Join-Path $PSScriptRoot '../../../Portus'),
    [string]$LoricaRepo = (Join-Path $PSScriptRoot '../../../Lorica'),
    [string]$OpenSslRoot = 'C:/Program Files/OpenSSL-Win64',
    [string]$BuildDir = 'build/review'
)
$ErrorActionPreference = 'Stop'
$root = (Resolve-Path (Join-Path $PSScriptRoot '../..')).Path
$build = Join-Path $root $BuildDir

function Read-Pin([string]$name) {
    $yml = Get-Content (Join-Path $root '.github/workflows/cpp.yml') -Raw
    $m = [regex]::Match($yml, "(?m)^\s*$name\s*:\s*([0-9a-f]{40})")
    if (-not $m.Success) { throw "$name not found in cpp.yml" }
    return $m.Groups[1].Value
}

function Export-Pinned([string]$repo, [string]$ref, [string]$dest) {
    if (Test-Path $dest) { Remove-Item -Recurse -Force $dest }
    New-Item -ItemType Directory -Force $dest | Out-Null
    $tar = "$dest.tar"
    git -C $repo archive --format=tar -o $tar $ref
    if ($LASTEXITCODE -ne 0) { throw "git archive $repo $ref failed (fetch the pinned commit into $repo)" }
    tar -xf $tar -C $dest
    if ($LASTEXITCODE -ne 0) { throw "tar -xf $tar failed" }
    Remove-Item $tar
}

$vswhere = Join-Path ${env:ProgramFiles(x86)} 'Microsoft Visual Studio/Installer/vswhere.exe'
$vs = & $vswhere -latest -products * -property installationPath
if (-not $vs) { throw 'Visual Studio (for vcvars64 and Ninja) was not found' }
$vcvars = Join-Path $vs 'VC/Auxiliary/Build/vcvars64.bat'
$ninjaDir = Join-Path $vs 'Common7/IDE/CommonExtensions/Microsoft/CMake/Ninja'
$llvm = 'C:/Program Files/LLVM/bin'
if (-not (Test-Path (Join-Path $llvm 'clang-cl.exe'))) { throw "clang-cl was not found in $llvm" }

$deps = Join-Path $build 'deps'
Export-Pinned $PortusRepo (Read-Pin 'PORTUS_REF') (Join-Path $deps 'portus')
Export-Pinned $LoricaRepo (Read-Pin 'LORICA_REF') (Join-Path $deps 'lorica')

$clang = '-DCMAKE_C_COMPILER=clang-cl -DCMAKE_CXX_COMPILER=clang-cl -DCMAKE_LINKER=lld-link -DCMAKE_MSVC_RUNTIME_LIBRARY=MultiThreaded ' +
    '"-DCMAKE_C_FLAGS=/DWIN32 /D_WINDOWS -Wno-overriding-option" "-DCMAKE_CXX_FLAGS=/DWIN32 /D_WINDOWS /EHsc -Wno-overriding-option"'
$prefix = Join-Path $deps 'lorica-install'
$steps = @(
    "cmake -S `"$deps/lorica`" -B `"$build/lorica`" -G Ninja -DCMAKE_BUILD_TYPE=Release -DBUILD_TESTING=OFF $clang",
    "cmake --build `"$build/lorica`"",
    "cmake --install `"$build/lorica`" --prefix `"$prefix`"",
    "cmake -S `"$root/cpp`" -B `"$build/lictor`" -G Ninja -DCMAKE_BUILD_TYPE=Release $clang `"-DPORTUS_SOURCE_DIR=$deps/portus/cpp`" `"-DCMAKE_PREFIX_PATH=$prefix`" `"-DOPENSSL_ROOT_DIR=$OpenSslRoot`" -DOPENSSL_USE_STATIC_LIBS=ON -DOPENSSL_MSVC_STATIC_RT=ON",
    "cmake --build `"$build/lictor`"",
    "ctest --test-dir `"$build/lictor`" --output-on-failure --no-tests=error --repeat until-pass:2"
)
$bat = Join-Path $build 'review-build-test.cmd'
$lines = @('@echo off', "call `"$vcvars`" >nul", "set `"PATH=$llvm;$ninjaDir;%PATH%`"")
foreach ($s in $steps) { $lines += "echo === $s"; $lines += "$s || exit /b 1" }
$lines += 'exit /b 0'
Set-Content -Path $bat -Value $lines -Encoding ascii
cmd /c "`"$bat`""
exit $LASTEXITCODE
