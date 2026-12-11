param([int]$procId)
Add-Type @"
using System; using System.Runtime.InteropServices;
public static class K { [DllImport("user32.dll")] public static extern bool PostMessage(IntPtr h, uint m, IntPtr w, IntPtr l); }
"@
$h=(Get-Process -Id $procId).MainWindowHandle
[K]::PostMessage($h,0x100,[IntPtr]0x70,[IntPtr]0x003B0001) | Out-Null; Start-Sleep -Milliseconds 150
[K]::PostMessage($h,0x101,[IntPtr]0x70,[IntPtr][long]0xC03B0001L) | Out-Null
