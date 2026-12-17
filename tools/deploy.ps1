# 从 Release 构建创建一个新目录，避免覆盖已有部署中的文件。
param(
    [Parameter(Mandatory=$true)][string]$QtPrefix,
    [Parameter(Mandatory=$true)][string]$MinGWBin,
    [Parameter(Mandatory=$true)][string]$BuildDir,
    [Parameter(Mandatory=$true)][string]$Destination
)
$ErrorActionPreference = 'Stop'
$source = (Resolve-Path -LiteralPath "$PSScriptRoot\..").Path
$QtPrefix = (Resolve-Path -LiteralPath $QtPrefix).Path
$MinGWBin = (Resolve-Path -LiteralPath $MinGWBin).Path
$exe = (Resolve-Path -LiteralPath "$BuildDir\LunarPhantasm.exe").Path
if ((Test-Path -LiteralPath $Destination) -and (Get-ChildItem -LiteralPath $Destination -Force)) {
    throw 'Choose a new deployment directory or an empty one.'
}
$dest = (New-Item -ItemType Directory -Path $Destination -Force).FullName
Copy-Item -LiteralPath $exe -Destination $dest
$oldPath = $env:Path
try {
    $env:Path = "$MinGWBin;$QtPrefix\bin;$oldPath"
    $exclude = 'qgif,qico,qsvg,qsvgicon,qsqlodbc,qsqlibase,qsqloci,qsqlpsql,qsqlmimer,windowsmediaplugin'
    & "$QtPrefix\bin\windeployqt.exe" --release --no-opengl-sw --no-system-d3d-compiler --no-system-dxc-compiler --no-translations --no-compiler-runtime --skip-plugin-types 'generic' --exclude-plugins $exclude "$dest\LunarPhantasm.exe"
    if ($LASTEXITCODE) { throw 'windeployqt failed' }
} finally {
    $env:Path = $oldPath
}
foreach ($name in 'libgcc_s_seh-1.dll','libstdc++-6.dll','libwinpthread-1.dll') {
    Copy-Item -LiteralPath "$MinGWBin\$name" -Destination $dest
}
Set-Content -LiteralPath "$dest\qt.conf" -Value "[Paths]`nPrefix=.`nPlugins=." -Encoding ascii
foreach ($plugin in 'platforms\qwindows.dll','imageformats\qjpeg.dll','sqldrivers\qsqlite.dll',
                    'networkinformation\qnetworklistmanager.dll','tls\qschannelbackend.dll',
                    'multimedia\ffmpegmediaplugin.dll') {
    if (!(Test-Path -LiteralPath "$dest\$plugin")) { throw "Missing plugin $plugin" }
}
$lic = (New-Item -ItemType Directory -Path "$dest\licenses" -Force).FullName
$toolLic = (Resolve-Path -LiteralPath "$MinGWBin\..\licenses").Path
foreach ($name in 'COPYING3','COPYING3.LIB','COPYING.LIB','COPYING.RUNTIME') {
    Copy-Item -LiteralPath "$toolLic\gcc\$name" -Destination "$lic\GCC-$name.txt"
}
Copy-Item -LiteralPath "$toolLic\mingw-w64\COPYING.MinGW-w64-runtime.txt" -Destination $lic
Copy-Item -LiteralPath "$toolLic\winpthreads\COPYING" -Destination "$lic\winpthreads.txt"
Copy-Item -LiteralPath "$source\assets\fonts\OFL.txt" -Destination $lic
Copy-Item -LiteralPath "$source\LICENSES.md" -Destination $dest
Copy-Item -LiteralPath "$source\docs\QuickStart.txt" -Destination "$dest\QuickStart.txt"
Write-Output "Ready: $dest\LunarPhantasm.exe"
