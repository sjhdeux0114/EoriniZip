param(
 [ValidateSet('AutoInstall','RegisterDevelopment','InstallSigned','Uninstall','Status')][string]$Action='Status',
 [string]$Directory,
 [string]$SignedPackage
)
$ErrorActionPreference='Stop'
if($PSVersionTable.PSEdition -eq 'Core'){throw 'Run this script with Windows PowerShell 5.1 (powershell.exe).'}

function Write-MenuLog([string]$Message){
 try{
  $logDir=Join-Path $env:LOCALAPPDATA 'EoriniZip'
  New-Item -ItemType Directory -Force $logDir | Out-Null
  $line='['+(Get-Date -Format 'yyyy-MM-dd HH:mm:ss')+'] '+$Message
  Add-Content -LiteralPath (Join-Path $logDir 'windows11-menu.log') -Value $line -Encoding UTF8
 }catch{}
}

function Test-DeveloperMode{
 try{
  $val=(Get-ItemProperty -LiteralPath 'HKLM:\SOFTWARE\Microsoft\Windows\CurrentVersion\AppModelUnlock' -Name 'AllowDevelopmentWithoutDevLicense' -ErrorAction SilentlyContinue).AllowDevelopmentWithoutDevLicense
  return ($val -eq 1)
 }catch{
  return $false
 }
}

function Invoke-ShellRefresh{
 try{
  if(-not ('EoriniZipShellNotification' -as [type])){
   Add-Type 'using System; using System.Runtime.InteropServices; public static class EoriniZipShellNotification { [DllImport("shell32.dll")] public static extern void SHChangeNotify(uint e, uint f, IntPtr a, IntPtr b); }'
  }
  [EoriniZipShellNotification]::SHChangeNotify(0x08000000,0,[IntPtr]::Zero,[IntPtr]::Zero)
 }catch{}
}

if($Action -eq 'Status'){
 $pkg=Get-AppxPackage -ErrorAction SilentlyContinue -Name EoriniZip.ContextMenu
 if($pkg){
  $pkg | Select-Object Name,Version,Status,InstallLocation
 }else{
  Write-Host 'EoriniZip.ContextMenu is not registered.'
  Write-Host ('DeveloperMode enabled: '+(Test-DeveloperMode))
 }
 return
}

if($Action -eq 'Uninstall'){
 $existing=Get-AppxPackage -ErrorAction SilentlyContinue -Name EoriniZip.ContextMenu
 if($existing){
  $existing | Remove-AppxPackage -ErrorAction Stop
  Write-MenuLog 'Uninstalled EoriniZip.ContextMenu package.'
 }else{
  Write-MenuLog 'Uninstall skipped: EoriniZip.ContextMenu not registered.'
 }
 Invoke-ShellRefresh
 return
}

if([Environment]::OSVersion.Version.Build -lt 22000){
 $msg='The modern context menu requires Windows 11 (build 22000 or later).'
 Write-MenuLog $msg
 if($Action -eq 'AutoInstall'){Write-Host $msg; return}
 throw $msg
}

if(-not $Directory){
 $Directory=if(Test-Path -LiteralPath (Join-Path $PSScriptRoot 'EoriniZip.exe')){$PSScriptRoot}else{Join-Path (Split-Path $PSScriptRoot) 'dist\EoriniZip'}
}
$Directory=(Resolve-Path -LiteralPath $Directory).Path
if(-not (Test-Path -LiteralPath (Join-Path $Directory 'EoriniZip.exe'))){throw 'EoriniZip.exe is missing.'}
if(-not (Test-Path -LiteralPath (Join-Path $Directory 'EoriniZipModernShell_v051.dll'))){throw 'Modern shell DLL is missing.'}
if(-not $SignedPackage){$SignedPackage=Join-Path $Directory 'Package\EoriniZip.ContextMenu.msix'}
$manifestPath=Join-Path $Directory 'Package\AppxManifest.xml'

$registered=$false
if($Action -eq 'InstallSigned' -or $Action -eq 'AutoInstall'){
 if(Test-Path -LiteralPath $SignedPackage){
  try{
   Add-AppxPackage -ErrorAction Stop -Path $SignedPackage -ExternalLocation $Directory -ForceApplicationShutdown -ForceUpdateFromAnyVersion
   Write-MenuLog "Installed signed sparse MSIX from $SignedPackage ($Directory)."
   $registered=$true
  }catch{
   Write-MenuLog "Signed MSIX install failed: $($_.Exception.Message)"
   if($Action -eq 'InstallSigned'){throw}
  }
 }elseif($Action -eq 'InstallSigned'){
  throw 'A signed context menu MSIX is required. The classic menu remains available under Show more options.'
 }else{
  Write-MenuLog "Signed MSIX not present at $SignedPackage."
 }
}

if((-not $registered) -and ($Action -eq 'RegisterDevelopment' -or $Action -eq 'AutoInstall')){
 if(($Action -eq 'RegisterDevelopment') -or (Test-DeveloperMode)){
  try{
   Add-AppxPackage -ErrorAction Stop -Register $manifestPath -ExternalLocation $Directory -ForceApplicationShutdown -ForceUpdateFromAnyVersion
   Write-MenuLog "Registered unpackaged AppxManifest from $manifestPath ($Directory)."
   $registered=$true
  }catch{
   Write-MenuLog "Manifest registration failed: $($_.Exception.Message)"
   if($Action -eq 'RegisterDevelopment'){throw}
  }
 }else{
  Write-MenuLog 'Skipped manifest registration: Windows Developer Mode is not enabled. Classic menu remains available under Show more options.'
 }
}

Invoke-ShellRefresh
if($registered){
 Get-AppxPackage -ErrorAction Stop -Name EoriniZip.ContextMenu | Select-Object Name,Version,Status,InstallLocation
 Write-Host 'Context menu registered. If it is not visible, restart Explorer or sign out and back in.'
}else{
 Write-Host 'Windows 11 top-level menu could not be registered (trusted MSIX or Developer Mode required). Classic menu remains available under Show more options.'
 if($Action -eq 'AutoInstall'){exit 2}
}
