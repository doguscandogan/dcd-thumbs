# Makes dist\dcd-thumbs-<version>.zip from an existing build.
$ErrorActionPreference = 'Stop'; Set-Location $PSScriptRoot
$v = (Get-Item build\DcdThumbs.dll).VersionInfo.ProductVersion
New-Item -ItemType Directory -Force dist | Out-Null
$zip = "dist\dcd-thumbs-$v.zip"
Compress-Archive -Force -DestinationPath $zip -Path build\DcdThumbs.dll, build\DcdThumbsWorker.exe, install.ps1, Install.cmd, Uninstall.cmd, README.md, LICENSE, THIRD-PARTY-NOTICES.txt
Get-FileHash $zip -Algorithm SHA256 | Format-List Hash, Path
