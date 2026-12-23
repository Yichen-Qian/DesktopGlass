param([Parameter(Mandatory)][string]$Msi)
$ErrorActionPreference = 'Stop'
$path = (Resolve-Path -LiteralPath $Msi).Path
Add-Type -TypeDefinition @"
using System;
using System.Runtime.InteropServices;

public static class InstallerCost {
    [DllImport("msi.dll", CharSet=CharSet.Unicode, ExactSpelling=true)]
    public static extern uint MsiOpenPackageExW(string path, uint options, out uint handle);
    [DllImport("msi.dll", CharSet=CharSet.Unicode, ExactSpelling=true)]
    public static extern uint MsiSetPropertyW(uint handle, string name, string value);
    [DllImport("msi.dll", CharSet=CharSet.Unicode, ExactSpelling=true)]
    public static extern uint MsiDoActionW(uint handle, string name);
    [DllImport("msi.dll", CharSet=CharSet.Unicode, ExactSpelling=true)]
    public static extern uint MsiGetTargetPathW(uint handle, string name, System.Text.StringBuilder value, ref uint length);
    [DllImport("msi.dll", CharSet=CharSet.Unicode, ExactSpelling=true)]
    public static extern uint MsiGetComponentStateW(uint handle, string component, out int installed, out int action);
    [DllImport("msi.dll")]
    public static extern uint MsiSetInternalUI(uint level, IntPtr owner);
    [DllImport("msi.dll")]
    public static extern uint MsiCloseHandle(uint handle);
}
"@
function Require-OK([uint32]$status, [string]$stage) {
    if ($status -ne 0) { throw "$stage returned Windows Installer error $status." }
}
function Test-Selection($desktop, $startup, [bool]$expectDesktop, [bool]$expectStartup) {
    [uint32]$handle = 0
    Require-OK ([InstallerCost]::MsiOpenPackageExW($path, 1, [ref]$handle)) 'Open package without installed-product state'
    try {
        if ($null -ne $desktop) { Require-OK ([InstallerCost]::MsiSetPropertyW($handle,'DG_DESKTOP_SHORTCUT',[string]$desktop)) 'Set desktop preference' }
        if ($null -ne $startup) { Require-OK ([InstallerCost]::MsiSetPropertyW($handle,'DG_START_WITH_WINDOWS',[string]$startup)) 'Set startup preference' }
        $custom = Join-Path ([IO.Path]::GetTempPath()) 'DesktopGlass path test'
        if ($null -ne $desktop) {
            Require-OK ([InstallerCost]::MsiSetPropertyW($handle,'INSTALLFOLDER',$custom)) 'Choose custom directory'
        }
        # Costing evaluates the component conditions without executing any installation action.
        foreach ($name in 'CostInitialize','FileCost','CostFinalize') {
            Require-OK ([InstallerCost]::MsiDoActionW($handle,$name)) $name
        }
        $expected = @{ DesktopGlassProgram=$true; DesktopGlassShortcut=$true;
                       DesktopGlassDesktopLink=$expectDesktop; DesktopGlassLogon=$expectStartup }
        if ($null -ne $desktop) {
            $value = [Text.StringBuilder]::new([int]1024)
            $length = [uint32]$value.Capacity
            Require-OK ([InstallerCost]::MsiGetTargetPathW($handle,'INSTALLFOLDER',$value,[ref]$length)) 'Read target path'
            if ($value.ToString().TrimEnd('\') -ne $custom) { throw 'Installer ignored the selected directory.' }
        }
        foreach ($name in $expected.Keys) {
            [int]$installed=0; [int]$action=0
            Require-OK ([InstallerCost]::MsiGetComponentStateW($handle,$name,[ref]$installed,[ref]$action)) "Component $name"
            if (($action -eq 3) -ne $expected[$name]) {
                throw "$($name): expected local=$($expected[$name]), Windows Installer action=$action."
            }
        }
        "Desktop shortcut=$expectDesktop; sign-in startup=$expectStartup; required components selected."
    } finally { [void][InstallerCost]::MsiCloseHandle($handle) }
}
$previous = [InstallerCost]::MsiSetInternalUI(2,[IntPtr]::Zero)
try {
    Test-Selection $null $null $true $false
    Test-Selection '' '' $false $false
    Test-Selection '' '1' $false $true
    Test-Selection '1' '1' $true $true
} finally { [void][InstallerCost]::MsiSetInternalUI($previous,[IntPtr]::Zero) }
