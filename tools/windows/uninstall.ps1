<#
.SYNOPSIS
  Removes what install.ps1 added: the Send to entry, the desktop icon and
  %LOCALAPPDATA%\Z\z-send.ps1.
#>
$paths = @(
    (Join-Path ([Environment]::GetFolderPath("SendTo")) "Z (VMware).lnk"),
    (Join-Path ([Environment]::GetFolderPath("Desktop")) "Send to Z.lnk"),
    (Join-Path ([Environment]::GetFolderPath("SendTo")) "Z (VMware).cmd"),
    (Join-Path ([Environment]::GetFolderPath("Desktop")) "Send to Z.cmd"),
    (Join-Path (Join-Path $env:LOCALAPPDATA "Z") "z-send.ps1")
)
foreach ($p in $paths) {
    if (Test-Path -LiteralPath $p) {
        Remove-Item -LiteralPath $p
        Write-Host "Removed $p"
    }
}
$dir = Join-Path $env:LOCALAPPDATA "Z"
if ((Test-Path -LiteralPath $dir) -and -not (Get-ChildItem -LiteralPath $dir)) {
    Remove-Item -LiteralPath $dir
}
