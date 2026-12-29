# Run as administrator (Install.cmd does that for you).
#   install.ps1                       all formats, leaving alone any format another program already handles
#   install.ps1 -Formats .psd,.psb    only these; formats left out are released again
#   install.ps1 -Force                also take over formats handled by another program (restored on uninstall)
#   install.ps1 -Uninstall
[CmdletBinding()]
param([switch]$Uninstall, [switch]$Force,
      [string[]]$Formats)
$all = @('.psd', '.psb', '.psdt', '.ai', '.ait', '.eps', '.pdf', '.svg', '.svgz', '.indd', '.indt', '.sketch', '.kra', '.ora')
$ErrorActionPreference = 'Stop'
$id = '{7C0E6B52-3D0B-4E0C-9A5E-6B1F2D8C41A7}'; $thumb = '{e357fccd-a995-4576-b01f-234630154e96}'
$dir = "$env:ProgramFiles\DcdThumbs"; $dll = "$dir\DcdThumbs.dll"; $files = 'DcdThumbs.dll', 'DcdThumbsWorker.exe'
$c = 'HKLM:\SOFTWARE\Classes'; $user = 'HKCU:\Software\Classes'; $own = "$c\CLSID\$id"
$approved = 'HKLM:\SOFTWARE\Microsoft\Windows\CurrentVersion\Shell Extensions\Approved'
Add-Type -Namespace Dcd -Name Native -MemberDefinition @'
[DllImport("shell32.dll")] public static extern void SHChangeNotify(int e, int f, IntPtr a, IntPtr b);
[DllImport("kernel32.dll", CharSet = CharSet.Unicode)] public static extern bool MoveFileEx(string a, IntPtr b, int f);
'@

# The registry is used directly: PowerShell's own registry commands take seconds each under Classes.
function Get-Hive($Path) { if ($Path -like 'HKLM:*') { [Microsoft.Win32.Registry]::LocalMachine } else { [Microsoft.Win32.Registry]::CurrentUser } }
function Get-Default($Path) { $k = (Get-Hive $Path).OpenSubKey($Path.Substring(6)); if ($k) { $k.GetValue(''); $k.Close() } }
function Set-Default($Path, $Value) { $k = (Get-Hive $Path).CreateSubKey($Path.Substring(6)); $k.SetValue('', $Value); $k.Close() }

# Windows may have the files loaded. They can then be renamed but not deleted, so the old copies go at the next restart.
function Remove-Files {
    foreach ($f in $files) {
        if (-not (Test-Path "$dir\$f")) { continue }
        try { Remove-Item "$dir\$f" }
        catch { $old = "$dir\old-$([guid]::NewGuid().ToString('N')).tmp"; Move-Item "$dir\$f" $old; [void][Dcd.Native]::MoveFileEx($old, [IntPtr]::Zero, 4) }
    }
    Get-ChildItem $dir -Filter 'old-*.tmp' -ErrorAction SilentlyContinue | Remove-Item -ErrorAction SilentlyContinue
}

# Gives formats back to whatever handled them before, if that is still installed.
function Remove-Formats([string[]]$Keep) {
    $before = Get-Item "$own\Previous" -ErrorAction SilentlyContinue
    $root = (Get-Hive $c).OpenSubKey($c.Substring(6), $true)
    foreach ($e in $root.GetSubKeyNames() | Where-Object { $_ -like '.*' -and $_ -notin $Keep }) {
        if ((Get-Default "$c\$e\ShellEx\$thumb") -ne $id) { continue }
        $old = if ($before) { $before.GetValue($e) }
        if ($old -and $root.OpenSubKey("CLSID\$old")) { Set-Default "$c\$e\ShellEx\$thumb" $old; continue }
        $root.DeleteSubKeyTree("$e\ShellEx\$thumb")
        foreach ($k in "$e\ShellEx", $e) {
            $x = $root.OpenSubKey($k)
            if (-not $x.SubKeyCount -and -not $x.ValueCount) { $root.DeleteSubKey($k) }
            $x.Close()
        }
    }
    $root.Close()
}

if (-not [Environment]::Is64BitProcess) { throw 'Run this in 64-bit PowerShell.' }
if ($Uninstall) {
    Remove-Formats
    if (Test-Path $own) { Remove-Item $own -Recurse }
    Remove-ItemProperty $approved $id -ErrorAction SilentlyContinue
    Remove-Files
    if (Test-Path $dir) { if (Get-ChildItem $dir) { [void][Dcd.Native]::MoveFileEx($dir, [IntPtr]::Zero, 4) } else { Remove-Item $dir } }
    'DCD Thumbs removed.'
} else {
    $Formats = @($Formats -split '[,;\s]+' | Where-Object { $_ } | ForEach-Object { '.' + $_.Trim('.').ToLowerInvariant() })
    if (-not $Formats) { $Formats = $all }
    $odd = $Formats | Where-Object { $_ -notin $all }
    if ($odd) { throw "Not supported: $odd. Choose from: $all" }
    $src = $PSScriptRoot, "$PSScriptRoot\build" | Where-Object { $d = $_; -not ($files | Where-Object { -not (Test-Path -LiteralPath "$d\$_") }) } | Select-Object -First 1
    if (-not $src) { throw "$($files -join ' and ') not found next to this script. Extract the whole zip first." }
    New-Item -ItemType Directory -Force $dir | Out-Null
    Remove-Files
    foreach ($f in $files) { Copy-Item -LiteralPath "$src\$f" "$dir\$f" }
    Remove-Formats $Formats
    foreach ($k in $own, "$own\InprocServer32", "$own\Previous") { if (-not (Test-Path $k)) { New-Item $k -Force | Out-Null } }
    Set-Item $own 'DCD Thumbs'
    Set-Item "$own\InprocServer32" $dll
    Set-ItemProperty "$own\InprocServer32" ThreadingModel Apartment
    Set-ItemProperty $approved $id 'DCD Thumbs'
    foreach ($e in $Formats) {
        $p = "$c\$e\ShellEx\$thumb"
        $now = Get-Default $p
        if ($now -and $now -ne $id) {
            if (-not $Force) { "$e skipped: another program already shows its thumbnails. Use -Force to replace it."; continue }
            Set-ItemProperty "$own\Previous" $e $now
        }
        Set-Default $p $id
        # A registration for this user only, or one on the file type, wins over ours and is not ours to change.
        $type = [Microsoft.Win32.Registry]::GetValue("HKEY_CURRENT_USER\Software\Microsoft\Windows\CurrentVersion\Explorer\FileExts\$e\UserChoice", 'ProgId', '')
        if (-not $type) { $type = Get-Default "$c\$e" }
        $over = @("$user\$e") + $(if ($type) { "$user\$type", "$c\$type" })
        if ($over | ForEach-Object { Get-Default "$_\ShellEx\$thumb" } | Where-Object { $_ -and $_ -ne $id }) {
            "$e is still shown by another program. Turn its thumbnails off there if you want this one."
        }
    }
    'DCD Thumbs installed. Press F5 in open folders.'
}
[Dcd.Native]::SHChangeNotify(0x08000000, 0, [IntPtr]::Zero, [IntPtr]::Zero)
