$ErrorActionPreference = 'Stop'
$root = $PSScriptRoot
$gpp = Get-Command g++ -ErrorAction SilentlyContinue
if (-not $gpp) { throw 'g++ not found. Install a C++17 compiler, or use CMake.' }
$build = Join-Path $root 'build'
New-Item -ItemType Directory -Force -Path $build | Out-Null
$flags = @('-std=c++17','-O2','-Wall','-Wextra','-Wpedantic','-I', (Join-Path $root 'include'))
$main = Join-Path $build 'elevator_sim.exe'
$tests = Join-Path $build 'elevator_tests.exe'
$core = @((Join-Path $root 'src/sim.cpp'),(Join-Path $root 'src/experiments.cpp'))
& $gpp.Source @flags @core (Join-Path $root 'src/main.cpp') -static -o $main
if ($LASTEXITCODE -ne 0) { throw 'Application compilation failed' }
& $gpp.Source @flags @core (Join-Path $root 'tests/tests.cpp') -static -o $tests
if ($LASTEXITCODE -ne 0) { throw 'Test compilation failed' }
Write-Host "Built $main"
& $tests
if ($LASTEXITCODE -ne 0) { throw 'Tests failed' }
