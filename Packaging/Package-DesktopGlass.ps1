param(
    [Parameter(Mandatory)] [string] $DesktopGlassExe,
    [Parameter(Mandatory)] [string] $OutputDirectory,
    [string] $Wix = 'wix'
)
$ErrorActionPreference = 'Stop'
$exe = Get-Item -LiteralPath $DesktopGlassExe
if ($exe.Name -ne 'DesktopGlass.exe' -or $exe.PSIsContainer) { throw 'Expected the published DesktopGlass.exe.' }
$gpu = Get-Item -LiteralPath (Join-Path $exe.DirectoryName 'DesktopGlass.GpuTaskbar.dll')
if ($gpu.PSIsContainer) { throw 'Expected the published Taskbar GPU DLL.' }
$workerDir = Get-Item -LiteralPath (Join-Path $exe.DirectoryName 'TaskbarSplit')
if (!$workerDir.PSIsContainer) { throw 'Expected the split taskbar renderer payload.' }
$splitWorker = Get-Item -LiteralPath (Join-Path $workerDir.FullName 'DesktopGlass.SplitRim.exe')
$taskbarOptics = Get-Item -LiteralPath (Join-Path $workerDir.FullName 'Hybrid.hlsl')
$panelOptics = Get-Item -LiteralPath (Join-Path $workerDir.FullName 'PanelOptics.hlsl')
if ($splitWorker.PSIsContainer -or $taskbarOptics.PSIsContainer -or $panelOptics.PSIsContainer) {
    throw 'Expected renderer binaries and shader files.'
}
$version = $exe.VersionInfo.ProductVersion.Split('+')[0]
if ($version -notmatch '^\d+\.\d+\.\d+$') { throw "Unsupported product version: $version" }
$out = $ExecutionContext.SessionState.Path.GetUnresolvedProviderPathFromPSPath($OutputDirectory)
if ((Test-Path -LiteralPath $out) -and @(Get-ChildItem -LiteralPath $out -Force).Count) {
    throw 'The packaging output directory must be empty.'
}
[void][IO.Directory]::CreateDirectory($out)
$prefix = "DesktopGlass-${version}-win-x64"
$msi = Join-Path $out "$prefix.msi"
$zip = Join-Path $out "$prefix-portable.zip"
& $Wix build -arch x64 -ext WixToolset.UI.wixext -d "Payload=$($exe.FullName)" -d "GpuPayload=$($gpu.FullName)" -d "SplitWorker=$($splitWorker.FullName)" -d "TaskbarOptics=$($taskbarOptics.FullName)" -d "PanelOptics=$($panelOptics.FullName)" -d "ProductVersion=$version" -o $msi (Join-Path $PSScriptRoot 'DesktopGlass.wxs') (Join-Path $PSScriptRoot 'InstallOptions.wxs')
if ($LASTEXITCODE -ne 0 -or !(Test-Path -LiteralPath $msi -PathType Leaf)) { throw "MSI build failed: $LASTEXITCODE" }
$stage = [IO.Directory]::CreateDirectory((Join-Path $out ('.portable-' + [guid]::NewGuid().ToString('N'))))
try {
    Copy-Item -LiteralPath $exe.FullName,$gpu.FullName -Destination $stage.FullName
    $workerStage = [IO.Directory]::CreateDirectory((Join-Path $stage.FullName 'TaskbarSplit'))
    Copy-Item -LiteralPath $splitWorker.FullName,$taskbarOptics.FullName,$panelOptics.FullName -Destination $workerStage.FullName
    Compress-Archive -LiteralPath "$($stage.FullName)\DesktopGlass.exe","$($stage.FullName)\DesktopGlass.GpuTaskbar.dll",$workerStage.FullName -DestinationPath $zip -CompressionLevel Optimal
} finally {
    foreach ($file in @("$($workerStage.FullName)\DesktopGlass.SplitRim.exe","$($workerStage.FullName)\Hybrid.hlsl","$($workerStage.FullName)\PanelOptics.hlsl","$($stage.FullName)\DesktopGlass.exe","$($stage.FullName)\DesktopGlass.GpuTaskbar.dll")) {
        if (Test-Path -LiteralPath $file -PathType Leaf) { Remove-Item -LiteralPath $file }
    }
    if ($workerStage -and (Test-Path -LiteralPath $workerStage.FullName)) { [IO.Directory]::Delete($workerStage.FullName) }
    [IO.Directory]::Delete($stage.FullName)
}
Get-FileHash -LiteralPath $msi,$zip | Select-Object Hash,Path
