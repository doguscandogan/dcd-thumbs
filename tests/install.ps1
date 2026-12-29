# Installs from the packaged zip, has Windows itself draw a file, and uninstalls. Needs administrator rights.
# Meant for a throwaway machine: it ends with DCD Thumbs removed.
$ErrorActionPreference = 'Stop'
$root = Split-Path $PSScriptRoot
$zip = @(Get-ChildItem "$root\dist\*.zip")
if ($zip.Count -ne 1) { throw "Expected one zip in dist, found $($zip.Count)" }
$tmp = Join-Path ([IO.Path]::GetTempPath()) "dcd [$([guid]::NewGuid().ToString('N').Substring(0, 8))]"
Add-Type -AssemblyName System.IO.Compression.FileSystem
[IO.Compression.ZipFile]::ExtractToDirectory($zip[0].FullName, $tmp)

function Get-Registered {
    $classes = [Microsoft.Win32.Registry]::LocalMachine.OpenSubKey('SOFTWARE\Classes')
    @($classes.GetSubKeyNames() | Where-Object {
        $k = if ($_ -like '.*') { $classes.OpenSubKey("$_\ShellEx\{e357fccd-a995-4576-b01f-234630154e96}") }
        $k -and $k.GetValue('') -eq '{7C0E6B52-3D0B-4E0C-9A5E-6B1F2D8C41A7}'
    }).Count
}
function Invoke-Script([string[]]$More) {
    # Windows PowerShell, as Install.cmd does
    powershell -NoProfile -ExecutionPolicy Bypass -File "$tmp\install.ps1" @More
    if ($LASTEXITCODE) { throw "install.ps1 $More failed" }
}
Add-Type -TypeDefinition @'
using System; using System.Runtime.InteropServices;
public static class Shell {
    [StructLayout(LayoutKind.Sequential)] public struct Size { public int X, Y; }
    [ComImport, Guid("bcc18b79-ba16-442f-80c4-8a59c30c463b"), InterfaceType(ComInterfaceType.InterfaceIsIUnknown)]
    interface IFactory { [PreserveSig] int GetImage(Size size, int flags, out IntPtr bitmap); }
    [DllImport("shell32.dll", CharSet = CharSet.Unicode, PreserveSig = false)]
    static extern void SHCreateItemFromParsingName(string path, IntPtr bind, [In] ref Guid id, [MarshalAs(UnmanagedType.Interface)] out IFactory item);
    public static int Thumbnail(string path) {
        Guid id = typeof(IFactory).GUID; IFactory f; IntPtr b;
        SHCreateItemFromParsingName(path, IntPtr.Zero, ref id, out f);
        return f.GetImage(new Size { X = 256, Y = 256 }, 8, out b);  // 8: a thumbnail or an error, never the icon
    }
}
'@

Invoke-Script
$n = Get-Registered; if ($n -ne 14) { throw "Expected 14 formats, found $n" }
$sample = Join-Path ([IO.Path]::GetTempPath()) "sample-$([guid]::NewGuid().ToString('N')).svg"
Set-Content $sample '<svg xmlns="http://www.w3.org/2000/svg" width="40" height="30"><rect width="40" height="30" fill="red"/></svg>'
$hr = [Shell]::Thumbnail($sample); if ($hr) { throw ('Windows got no thumbnail: 0x{0:X8}' -f $hr) }
Invoke-Script -More '-Formats', '.psd,.svg'
$n = Get-Registered; if ($n -ne 2) { throw "Expected 2 formats, found $n" }
Invoke-Script -More '-Uninstall'
$n = Get-Registered; if ($n) { throw "$n formats left after uninstall" }

# A format taken over with -Force goes back to its previous handler, unless that one is gone by then.
$classes = 'HKLM:\SOFTWARE\Classes'; $other = '{11111111-1111-1111-1111-111111111111}'
$key = "$classes\.kra\ShellEx\{e357fccd-a995-4576-b01f-234630154e96}"
foreach ($gone in $false, $true) {
    New-Item $key, "$classes\CLSID\$other" -Force | Out-Null; Set-Item $key $other
    Invoke-Script -More '-Formats', '.kra'
    if (Get-Registered) { throw 'A handler was replaced without -Force' }
    Invoke-Script -More '-Formats', '.kra', '-Force'
    $n = Get-Registered; if ($n -ne 1) { throw "Expected .kra to be taken over, found $n formats" }
    if ($gone) { Remove-Item "$classes\CLSID\$other" }
    Invoke-Script -More '-Uninstall'
    if ($gone) { if (Test-Path "$classes\.kra") { throw '.kra is left in the registry' } }
    elseif ((Get-Item $key).GetValue('') -ne $other) { throw 'The previous handler was not put back' }
}
Remove-Item -LiteralPath $tmp -Recurse; Remove-Item $sample
'Installed, drawn by Windows, narrowed to two formats, uninstalled, and a previous handler put back.'
