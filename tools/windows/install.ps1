<#
.SYNOPSIS
  Adds Z to the Send to menu of the Explorer, and a "Send to Z" icon on the
  desktop: files dropped on it go to the desktop of Z.

.DESCRIPTION
  Copies z-send.ps1 into %LOCALAPPDATA%\Z and writes two small .cmd files
  that run it: one in the Send to folder, one on the desktop. Nothing else
  is changed; uninstall.ps1 removes them. Everything goes into your own
  profile: no administrator rights are needed.

  Where scripts are forbidden by the administrator of the machine, use the
  Debian route instead (tools/zput.py, see About("Desk") in Z).

  Run it once, from this folder:
    powershell -ExecutionPolicy Bypass -File install.ps1

  The virtual machine of Z needs a second serial port on a named pipe:
  Settings, Add, Serial Port, Use named pipe, \\.\pipe\zwin,
  "This end is the server", "The other end is an application",
  Connect at power on.
#>
$ErrorActionPreference = "Stop"

$dir = Join-Path $env:LOCALAPPDATA "Z"
New-Item -ItemType Directory -Force -Path $dir | Out-Null
$script = Join-Path $dir "z-send.ps1"
Copy-Item -LiteralPath (Join-Path $PSScriptRoot "z-send.ps1") -Destination $script -Force
Unblock-File -LiteralPath $script

$line = "@powershell.exe -NoProfile -ExecutionPolicy Bypass -File `"$script`" %*"
$sendto = Join-Path ([Environment]::GetFolderPath("SendTo")) "Z (VMware).cmd"
$desktop = Join-Path ([Environment]::GetFolderPath("Desktop")) "Send to Z.cmd"
Set-Content -LiteralPath $sendto -Value $line -Encoding ASCII
Set-Content -LiteralPath $desktop -Value $line -Encoding ASCII

Write-Host "Installed:"
Write-Host "  $script"
Write-Host "  $sendto      (right click a file, Send to, Z)"
Write-Host "  $desktop     (drop files on it)"
