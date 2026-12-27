param([Parameter(Mandatory)] [string] $OutputDirectory, [switch] $Verify)

$ErrorActionPreference = 'Stop'
$output = $ExecutionContext.SessionState.Path.GetUnresolvedProviderPathFromPSPath($OutputDirectory)
if (Test-Path -LiteralPath $output) {
    $entry = Get-Item -LiteralPath $output -Force
    if (!$entry.PSIsContainer -or ($entry.Attributes -band [IO.FileAttributes]::ReparsePoint) -or
        @(Get-ChildItem -LiteralPath $output -Force).Count -ne 0) {
        throw "The output directory must be new or empty: $output"
    }
}
$parent = [IO.Directory]::CreateDirectory([IO.Path]::GetDirectoryName($output))
if ($parent.Attributes -band [IO.FileAttributes]::ReparsePoint) { throw "Output parent is a reparse point." }
$stage = [IO.Directory]::CreateDirectory((Join-Path $parent.FullName ('.desktopglass-' + [guid]::NewGuid().ToString('N'))))
$vswhere = Join-Path ${env:ProgramFiles(x86)} 'Microsoft Visual Studio\Installer\vswhere.exe'
$vs = & $vswhere -latest -products '*' -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath |
    Select-Object -First 1
if (-not $vs) { throw 'Visual Studio with the x64 C++ build tools is required.' }
Import-Module (Join-Path $vs 'Common7\Tools\Microsoft.VisualStudio.DevShell.dll')
Enter-VsDevShell -VsInstallPath $vs -SkipAutomaticLocation -DevCmdArguments '-arch=x64 -host_arch=x64'

$source = Join-Path $PSScriptRoot 'StartMaterialSource'
$protocol = Get-Content -LiteralPath (Join-Path $PSScriptRoot 'MaterialProtocol.json') -Raw | ConvertFrom-Json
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
if ($wireName -notmatch '^[A-Za-z0-9.]+$' -or $frameHeader -ne 16 -or $mapHeader -ne 8 -or
    $minDimension -lt 1 -or $minDimension -gt $maxDimension -or $maxDimension -gt 2200 -or
    $taskbarMap -notmatch '^[A-Za-z0-9]+$' -or $trayMap -notmatch '^[A-Za-z0-9]+$' -or
    $targetCapacity -lt 1 -or $targetCapacity -gt 128) {
    throw 'The frame protocol metadata is invalid.'
}
$build = Join-Path $stage.FullName 'native'
[void][IO.Directory]::CreateDirectory($build)
# Compile native files by relative name so C++/WinRT source-location strings
# cannot include the builder's profile or checkout path.
Copy-Item -LiteralPath $source -Destination (Join-Path $build 'MaterialSource') -Recurse
Copy-Item -LiteralPath (Join-Path $PSScriptRoot 'TaskbarGpu') -Destination (Join-Path $build 'TaskbarGpu') -Recurse
$splitSource = Join-Path $PSScriptRoot 'TaskbarSplit'
$splitStage = [IO.Directory]::CreateDirectory((Join-Path $build 'TaskbarSplit'))
foreach ($name in 'LiveRim.cpp','DesktopReader.h','DesktopRelay.h','BackdropFeed.cpp','BackdropFeed.h','TaskbarSourceMask.h','RatePolicy.h','FixedRim.h','PanelAppearance.h','PanelRim.h','Hybrid.hlsl','PanelOptics.hlsl') {
    Copy-Item -LiteralPath (Join-Path $splitSource $name) -Destination $splitStage.FullName
}
Copy-Item -LiteralPath (Join-Path $source 'SubsurfaceRimTrial.h') -Destination $splitStage.FullName
Copy-Item -LiteralPath (Join-Path $source 'BackdropLink.h') -Destination $splitStage.FullName
Copy-Item -LiteralPath (Join-Path $PSScriptRoot 'TaskbarGpu\DesktopFeed.h') -Destination $splitStage.FullName
$splitExe = Join-Path $splitStage.FullName 'DesktopGlass.SplitRim.exe'
Push-Location -LiteralPath $splitStage.FullName
try {
    $fxc = Get-Command fxc.exe -CommandType Application -ErrorAction SilentlyContinue | Select-Object -First 1
    $fxcPath = if ($fxc) { $fxc.Source } elseif ($env:WindowsSdkVerBinPath) {
        Join-Path $env:WindowsSdkVerBinPath 'x64\fxc.exe'
    }
    if (!$fxcPath -or !(Test-Path -LiteralPath $fxcPath -PathType Leaf)) {
        throw 'Windows SDK shader compiler (fxc.exe) is required.'
    }
    # Emit bytecode headers into this isolated build, not the source tree or installed payload.
    function Build-RimShaders([string]$Prefix, [string]$Source, [string[]]$Defines = @()) {
        foreach ($kind in 'Vs','Ps') {
            $symbol = $Prefix + $kind
            & $fxcPath /nologo /O3 @Defines /T ($kind.ToLowerInvariant() + '_5_0') /E ($kind.ToUpperInvariant()) /Fh "$symbol.generated.h" /Vn $symbol $Source
            if ($LASTEXITCODE -ne 0) { throw "$symbol shader build failed." }
        }
    }
    Copy-Item -LiteralPath (Join-Path $build 'TaskbarGpu\OutputRoute.h') -Destination $splitStage.FullName
    Build-RimShaders Orient ..\TaskbarGpu\Orient.hlsl
    foreach ($kind in 'Vs','Ps') {
        Copy-Item -LiteralPath "Orient$kind.generated.h" -Destination (Join-Path $build 'TaskbarGpu')
    }
    Build-RimShaders Taskbar Hybrid.hlsl
    Build-RimShaders Panel PanelOptics.hlsl @('/D','DG_PANEL=1')
    & cl.exe /nologo /std:c++20 /utf-8 /EHsc /O2 /MT /DNOMINMAX LiveRim.cpp BackdropFeed.cpp windowsapp.lib user32.lib gdi32.lib dxgi.lib d3d11.lib d3dcompiler.lib dcomp.lib dwmapi.lib /link /OUT:DesktopGlass.SplitRim.exe /Brepro
    if ($LASTEXITCODE -ne 0 -or !(Test-Path -LiteralPath $splitExe -PathType Leaf)) { throw 'Split rim build failed.' }
    if ($Verify) {
        & $splitExe --self-test
        if ($LASTEXITCODE -ne 0) { throw 'Split rim schedule test failed.' }
        & $splitExe --verify-rim-shaders
        if ($LASTEXITCODE -ne 0) { throw 'Embedded rim shader test failed.' }
    }
} finally { Pop-Location }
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
$component = Join-Path $build "DesktopGlass.StartMaterial.v$componentRevision.dll"
$compileArgs = @('/nologo','/std:c++20','/utf-8','/EHsc','/O2','/MT','/LD','/DNOMINMAX',
    '/I.',
    'MaterialSource\ShellHost.cpp','MaterialSource\GlassFrameReader.cpp','MaterialSource\StartXamlTree.cpp',
    'MaterialSource\StartMaterial.cpp','MaterialSource\GlassOptics.cpp','MaterialSource\StartGlint.cpp',
    'MaterialSource\SearchGlass.cpp','MaterialSource\SearchMenuRim.cpp','MaterialSource\BackdropBlur.cpp','MaterialSource\PopupGlass.cpp',
    'windowsapp.lib','user32.lib','gdi32.lib','dwmapi.lib','/link',
    '/DEF:MaterialSource\StartMaterial.def',"/OUT:$component",'/Brepro')
$gpu = Join-Path $build "DesktopGlass.GpuTaskbar.dll"
Push-Location -LiteralPath $build
try {
    & cl.exe @compileArgs
    if ($LASTEXITCODE -ne 0) { throw "Start material build failed ($LASTEXITCODE)." }
    $gpuSource = Join-Path $build 'TaskbarGpu'
    $shader = Get-Content -LiteralPath (Join-Path $gpuSource 'Refraction.hlsl') -Raw
    if (!$shader -or $shader.Contains(')DG_SHADER"')) { throw 'Invalid GPU shader source.' }
    $header = 'inline constexpr char ShaderText[] = R"DG_SHADER(' + $shader + ')DG_SHADER";'
    Set-Content -LiteralPath (Join-Path $build 'ShaderText.generated.h') -Value $header -Encoding utf8
    $gpuArgs = @('/nologo','/std:c++20','/utf-8','/EHsc','/O2','/MT','/LD',
        '/I.','TaskbarGpu\TaskbarGpu.cpp','TaskbarGpu\DesktopFeed.cpp',
        'd3d11.lib','d3dcompiler.lib','dxgi.lib','dxcore.lib','/link',"/OUT:$gpu",'/Brepro')
    & cl.exe @gpuArgs
    if ($LASTEXITCODE -ne 0 -or !(Test-Path -LiteralPath $gpu -PathType Leaf)) {
        throw "Taskbar GPU build failed ($LASTEXITCODE)."
    }
    if ($Verify) {
        $routeSource = Join-Path (Split-Path -Parent $PSScriptRoot) 'Tests\OutputRouteTests.cpp'
        & cl.exe /nologo /std:c++20 /EHsc /O2 /MT /DNOMINMAX /ITaskbarGpu $routeSource d3d11.lib user32.lib /Fe:OutputRouteTests.exe
        if ($LASTEXITCODE -ne 0) { throw 'Output tests could not build' }
        & .\OutputRouteTests.exe
        if ($LASTEXITCODE -ne 0) { throw 'Output route or rotation regression' }
        $linkTests = Join-Path (Split-Path -Parent $PSScriptRoot) 'Tests\BackdropLinkTests.cpp'
        & cl.exe /nologo /std:c++20 /EHsc /O2 /MT /DNOMINMAX $linkTests user32.lib gdi32.lib dwmapi.lib /Fe:BackdropLinkTests.exe
        if ($LASTEXITCODE -ne 0) { throw 'Backdrop source tests could not build' }
        & .\BackdropLinkTests.exe
        if ($LASTEXITCODE -ne 0) { throw 'Backdrop source regression' }
        $blurSource = Join-Path (Split-Path -Parent $PSScriptRoot) 'Tests\BlurInsetGeometryTests.cpp'
        & cl.exe /nologo /std:c++20 /EHsc /O2 /MT /DNOMINMAX $blurSource /Fe:BlurInsetGeometryTests.exe
        if ($LASTEXITCODE -ne 0) { throw 'Blur coverage tests could not build' }
        & .\BlurInsetGeometryTests.exe
        if ($LASTEXITCODE -ne 0) { throw 'Blur coverage regression' }
        Write-Output 'Full plate blur coverage and rounded clipping: OK'
        $testSource = Join-Path (Split-Path -Parent $PSScriptRoot) 'Tests\NativeMaterialTests.cpp'
        & cl.exe /nologo /std:c++20 /EHsc /O2 /MT /DNOMINMAX "/I$build" "/I$source" $testSource GlassOptics.obj windowsapp.lib user32.lib gdi32.lib /Fe:NativeMaterialTests.exe
        if ($LASTEXITCODE -ne 0) { throw "Native material test build failed ($LASTEXITCODE)." }
        & .\NativeMaterialTests.exe
        if ($LASTEXITCODE -ne 0) { throw "Native material tests failed ($LASTEXITCODE)." }
    }
} finally { Pop-Location }

$release = Join-Path $stage.FullName 'release'
$managed = Join-Path $stage.FullName 'managed'
$publishArgs = @('publish',(Join-Path $PSScriptRoot 'DesktopGlass.csproj'),'-c','Release','-r','win-x64',
    '--self-contained','true','-p:PublishSingleFile=true','-p:IncludeNativeLibrariesForSelfExtract=true',
    '-p:DebugType=None',"-p:StartMaterialBinary=$component",'--artifacts-path',$managed,'-o',$release)
& dotnet @publishArgs
if ($LASTEXITCODE -ne 0) { throw "DesktopGlass publish failed ($LASTEXITCODE)." }
if (!(Test-Path -LiteralPath (Join-Path $release 'DesktopGlass.exe') -PathType Leaf)) {
    throw "Missing published executable in $stage."
}
Copy-Item -LiteralPath $gpu -Destination $release
$splitPayload = [IO.Directory]::CreateDirectory((Join-Path $release 'TaskbarSplit'))
Copy-Item -LiteralPath $splitExe -Destination $splitPayload.FullName
foreach ($name in 'Hybrid.hlsl','PanelOptics.hlsl') {
    Copy-Item -LiteralPath (Join-Path $splitStage.FullName $name) -Destination $splitPayload.FullName
}
if (Test-Path -LiteralPath $output) { [IO.Directory]::Delete($output) } # Empty directories only.
[IO.Directory]::Move($release, $output)
$temporary = Get-Item -LiteralPath $stage.FullName -Force
if ($temporary.Parent.FullName -eq $parent.FullName -and $temporary.Name -match '^\.desktopglass-[a-f0-9]{32}$' -and
    !($temporary.Attributes -band [IO.FileAttributes]::ReparsePoint)) {
    try { [IO.Directory]::Delete($temporary.FullName, $true) }
    catch { Write-Warning "Could not remove this build's staging directory: $temporary" }
}
