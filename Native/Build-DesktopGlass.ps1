param([Parameter(Mandatory)] [string] $OutputDirectory)

$ErrorActionPreference = 'Stop'
$output = $ExecutionContext.SessionState.Path.GetUnresolvedProviderPathFromPSPath($OutputDirectory)
$vswhere = Join-Path ${env:ProgramFiles(x86)} 'Microsoft Visual Studio\Installer\vswhere.exe'
$vs = & $vswhere -latest -products '*' -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath |
    Select-Object -First 1
if (-not $vs) { throw 'Visual Studio with the x64 C++ build tools is required.' }
Import-Module (Join-Path $vs 'Common7\Tools\Microsoft.VisualStudio.DevShell.dll')
Enter-VsDevShell -VsInstallPath $vs -SkipAutomaticLocation -DevCmdArguments '-arch=x64 -host_arch=x64'

$source = Join-Path $PSScriptRoot 'StartMaterialSource'
$protocol = Get-Content -LiteralPath (Join-Path $PSScriptRoot 'MaterialProtocol.json') -Raw | ConvertFrom-Json
$revision = [int]$protocol.Revision
$panelRadius = [int]$protocol.PanelRadius
if ($revision -le 0 -or $panelRadius -le 0) { throw 'The material protocol metadata is invalid.' }
$build = Join-Path $PSScriptRoot 'obj\StartMaterial'
[void][IO.Directory]::CreateDirectory($build)
$component = Join-Path $build "DesktopGlass.StartMaterial.v$revision.dll"
$compileArgs = @('/nologo','/std:c++20','/utf-8','/EHsc','/O2','/MT','/LD','/DNOMINMAX',
    "/DDG_MATERIAL_REVISION=$revision", "/DDG_PANEL_RADIUS=$panelRadius",
    (Join-Path $source 'StartMaterial.cpp'),(Join-Path $source 'GlassOptics.cpp'),(Join-Path $source 'StartGlint.cpp'),
    (Join-Path $source 'SearchGlass.cpp'),(Join-Path $source 'BackdropBlur.cpp'),(Join-Path $source 'PopupGlass.cpp'),
    'windowsapp.lib','user32.lib','gdi32.lib','dwmapi.lib','/link',
    "/DEF:$source\StartMaterial.def","/OUT:$component",'/Brepro')
Push-Location -LiteralPath $build
try {
    & cl.exe @compileArgs
    if ($LASTEXITCODE -ne 0) { throw "Start material build failed ($LASTEXITCODE)." }
} finally { Pop-Location }

$publishArgs = @('publish',(Join-Path $PSScriptRoot 'DesktopGlass.csproj'),'-c','Release','-r','win-x64',
    '--self-contained','true','-p:PublishSingleFile=true','-p:IncludeNativeLibrariesForSelfExtract=true',
    '-p:DebugType=None',"-p:StartMaterialBinary=$component",'-o',$output)
& dotnet @publishArgs
if ($LASTEXITCODE -ne 0) { throw "DesktopGlass publish failed ($LASTEXITCODE)." }
