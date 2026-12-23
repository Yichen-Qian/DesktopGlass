$ErrorActionPreference='Stop'
$root = Split-Path -Parent $PSScriptRoot
Set-Location $root
$vswhere = Join-Path ${env:ProgramFiles(x86)} 'Microsoft Visual Studio\Installer\vswhere.exe'
$vs = & $vswhere -latest -products '*' -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath | Select-Object -First 1
Import-Module (Join-Path $vs 'Common7\Tools\Microsoft.VisualStudio.DevShell.dll')
Enter-VsDevShell -VsInstallPath $vs -SkipAutomaticLocation -DevCmdArguments '-arch=x64 -host_arch=x64'
[void][IO.Directory]::CreateDirectory("$root/artifacts/opening-fixture")
Set-Location "$root/artifacts/opening-fixture"
$protocol = Get-Content -LiteralPath (Join-Path $root 'Native/MaterialProtocol.json') -Raw | ConvertFrom-Json
$protocolRevision = [int]$protocol.ProtocolRevision
$componentRevision = [int]$protocol.ComponentRevision
$panelRadius = [int]$protocol.PanelRadius
if ($protocolRevision -ne 72 -or $componentRevision -le 0 -or $panelRadius -le 0) {
    throw 'The material protocol metadata is invalid or unsupported.'
}
$wireName = [string]$protocol.FrameMapName
$frameHeader = [int]$protocol.FrameHeaderBytes
$mapHeader = [int]$protocol.MapHeaderBytes
$minDimension = [int]$protocol.MinFrameDimension
$maxDimension = [int]$protocol.MaxFrameDimension
$taskbarMap = [string]$protocol.TaskbarMapName
$trayMap = [string]$protocol.TrayMapName
$targetCapacity = [int]$protocol.TargetCapacity
$build=$PWD.Path
@"
#define DG_PROTOCOL_REVISION $protocolRevision
#define DG_COMPONENT_REVISION $componentRevision
#define DG_PANEL_RADIUS $panelRadius
#define DG_FRAME_MAP_NAME L"$wireName"
#define DG_FRAME_HEADER_BYTES $frameHeader
#define DG_MAP_HEADER_BYTES $mapHeader
#define DG_MIN_FRAME_DIMENSION $minDimension
#define DG_MAX_FRAME_DIMENSION $maxDimension
#define DG_TASKBAR_MAP_NAME L"$taskbarMap"
#define DG_TRAY_MAP_NAME L"$trayMap"
#define DG_TARGET_CAPACITY $targetCapacity
"@ | Set-Content -LiteralPath (Join-Path $build 'MaterialWire.generated.h') -Encoding ascii

$source="../../Native/StartMaterialSource"
& cl.exe /DNEW_SURFACE /nologo /std:c++20 /utf-8 /EHsc /O1 /Gy /DNOMINMAX /I. "/I$source" ../../Tests/PopupOpeningFixture.cpp "$source/BackdropBlur.cpp" "$source/GlassOptics.cpp" "$source/StartGlint.cpp" windowsapp.lib user32.lib gdi32.lib dwmapi.lib /link /OPT:REF /MANIFEST:EMBED /MANIFESTINPUT:../../Tests/PopupSurfaceFixture.manifest
if($LASTEXITCODE){throw 'compile'}
& ./PopupOpeningFixture.exe
exit $LASTEXITCODE
