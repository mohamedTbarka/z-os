<#
.SYNOPSIS
  Adds Z to the Send to menu of the Explorer, and a "Send to Z" icon on the
  desktop: files dropped on it go to the desktop of Z.

.DESCRIPTION
  Copies z-send.ps1 into %LOCALAPPDATA%\Z and makes two shortcuts that run
  it: one in the Send to folder, one on the desktop. They are shortcuts to
  powershell.exe, not .cmd files, so the names of the files given to them
  reach the script as they are and no shell reads them as commands (a file
  named a&b.pdf stays a file). Nothing else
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
$source = Join-Path $PSScriptRoot "z-send.ps1"
if (-not (Test-Path -LiteralPath $source)) {
    Write-Host "z-send.ps1 is not next to install.ps1, in $PSScriptRoot."
    Write-Host "Download it too (tools/windows/z-send.ps1), into the same folder, and run install.ps1 again."
    exit 1
}
Copy-Item -LiteralPath $source -Destination $script -Force
Unblock-File -LiteralPath $script

$powershell = Join-Path $PSHOME "powershell.exe"
$shell = New-Object -ComObject WScript.Shell
function Shortcut($path) {
    $l = $shell.CreateShortcut($path)
    $l.TargetPath = $powershell
    $l.Arguments = "-NoProfile -ExecutionPolicy Bypass -File `"$script`""
    $l.WorkingDirectory = $dir
    $l.Description = "Send files to the desktop of Z"
    $l.Save()
}
$sendto = Join-Path ([Environment]::GetFolderPath("SendTo")) "Z (VMware).lnk"
$desktop = Join-Path ([Environment]::GetFolderPath("Desktop")) "Send to Z.lnk"
Shortcut $sendto
Shortcut $desktop
foreach ($old in @("Z (VMware).cmd", "Send to Z.cmd")) {   # left by an earlier version
    foreach ($where in @("SendTo", "Desktop")) {
        $p = Join-Path ([Environment]::GetFolderPath($where)) $old
        if (Test-Path -LiteralPath $p) { Remove-Item -LiteralPath $p }
    }
}

Write-Host "Installed:"
Write-Host "  $script"
Write-Host "  $sendto      (right click a file, Send to, Z)"
Write-Host "  $desktop     (drop files on it)"
