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
& $Wix build -arch x64 -d "Payload=$($exe.FullName)" -d "GpuPayload=$($gpu.FullName)" -d "ProductVersion=$version" -o $msi (Join-Path $PSScriptRoot 'DesktopGlass.wxs')
if ($LASTEXITCODE -ne 0 -or !(Test-Path -LiteralPath $msi -PathType Leaf)) { throw "MSI build failed: $LASTEXITCODE" }
Compress-Archive -LiteralPath $exe.FullName,$gpu.FullName -DestinationPath $zip -CompressionLevel Optimal
Get-FileHash -LiteralPath $msi,$zip | Select-Object Hash,Path
