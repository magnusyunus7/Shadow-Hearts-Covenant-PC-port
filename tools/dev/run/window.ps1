# window.ps1: the game's window and sound from outside. The other tools use it; by hand:
#   powershell -ExecutionPolicy Bypass -File tools\dev\run\window.ps1 -shot <process id> -out picture.png   the window's own picture, nothing else on the screen
#   powershell -ExecutionPolicy Bypass -File tools\dev\run\window.ps1 -mute <process id>                     mutes it in the Windows volume mixer as soon as it plays sound
param([int]$shot = 0, [int]$mute = 0, [string]$out = 'shot.png', [int]$secs = 90)
if ($shot) {
  Add-Type -AssemblyName System.Drawing
  Add-Type @"
using System; using System.Runtime.InteropServices;
public static class Win {
  [DllImport("user32.dll")] public static extern bool PrintWindow(IntPtr h, IntPtr dc, uint f);
  [DllImport("user32.dll")] public static extern bool GetClientRect(IntPtr h, out RECT r);
  [DllImport("user32.dll")] public static extern bool ShowWindow(IntPtr h, int c);
  [DllImport("user32.dll")] public static extern bool IsIconic(IntPtr h);
  [DllImport("user32.dll")] public static extern bool SetProcessDPIAware();
  public struct RECT { public int L, T, R, B; }
}
"@
  [Win]::SetProcessDPIAware() | Out-Null
  $p = Get-Process -Id $shot -ErrorAction SilentlyContinue
  if (-not $p -or $p.MainWindowHandle -eq 0) { "process $shot has no window"; exit 1 }
  $h = $p.MainWindowHandle
  if ([Win]::IsIconic($h)) { [Win]::ShowWindow($h, 4) | Out-Null; Start-Sleep -Milliseconds 500 }  # opened again without taking the focus
  $r = New-Object Win+RECT; [Win]::GetClientRect($h, [ref]$r) | Out-Null
  $bmp = New-Object System.Drawing.Bitmap ([Math]::Max(1, $r.R)), ([Math]::Max(1, $r.B))
  $g = [System.Drawing.Graphics]::FromImage($bmp); $dc = $g.GetHdc()
  [Win]::PrintWindow($h, $dc, 3) | Out-Null  # only the inside, also when the graphics chip drew it
  $g.ReleaseHdc($dc); $g.Dispose(); $bmp.Save($out); $bmp.Dispose()
  "saved $out"; exit 0
}
if (-not $mute) { 'window.ps1 -shot <process id> -out <file.png>   or   window.ps1 -mute <process id>'; exit 2 }
Add-Type -TypeDefinition @'
using System; using System.Runtime.InteropServices;
[ComImport,Guid("BCDE0395-E52F-467C-8E3D-C4579291692E")] class MMDE {}
[Guid("A95664D2-9614-4F35-A746-DE8DB63617E6"),InterfaceType(ComInterfaceType.InterfaceIsIUnknown)] interface IMMDeviceEnumerator { int EnumAudioEndpoints(int flow,int state,out IMMDeviceCollection c); }
[Guid("0BD7A1BE-7A1A-44DB-8397-CC5392387B5E"),InterfaceType(ComInterfaceType.InterfaceIsIUnknown)] interface IMMDeviceCollection { int GetCount(out int n); int Item(int i,out IMMDevice d); }
[Guid("D666063F-1587-4E43-81F1-B948E807363F"),InterfaceType(ComInterfaceType.InterfaceIsIUnknown)] interface IMMDevice { int Activate(ref Guid id,int ctx,IntPtr p,[MarshalAs(UnmanagedType.IUnknown)] out object o); }
[Guid("77AA99A0-1BD6-484F-8BC7-2C654C9A9B6F"),InterfaceType(ComInterfaceType.InterfaceIsIUnknown)] interface IAudioSessionManager2 { int a(); int b(); int GetSessionEnumerator(out IAudioSessionEnumerator e); }
[Guid("E2F5BB11-0570-40CA-ACDD-3AA01277DEE8"),InterfaceType(ComInterfaceType.InterfaceIsIUnknown)] interface IAudioSessionEnumerator { int GetCount(out int n); int GetSession(int i,[MarshalAs(UnmanagedType.IUnknown)] out object s); }
[Guid("bfb7ff88-7239-4fc9-8fa2-07c950be9c6d"),InterfaceType(ComInterfaceType.InterfaceIsIUnknown)] interface IAudioSessionControl2 { int a(); int b(); int c(); int d(); int e(); int f(); int g(); int h(); int i(); int j(); int k(); int GetProcessId(out uint pid); }
[Guid("87CE5498-68D6-44E5-9215-6DA47EF883D8"),InterfaceType(ComInterfaceType.InterfaceIsIUnknown)] interface ISimpleAudioVolume { int SetMasterVolume(float v,ref Guid g); int GetMasterVolume(out float v); int SetMute([MarshalAs(UnmanagedType.Bool)] bool m,ref Guid g); int GetMute([MarshalAs(UnmanagedType.Bool)] out bool m); }
public static class Mixer {
  public static int Mute(uint pid) { int done=0; IMMDeviceCollection c; ((IMMDeviceEnumerator)new MMDE()).EnumAudioEndpoints(0,1,out c); int n; c.GetCount(out n);
    for(int i=0;i<n;i++){ IMMDevice d; c.Item(i,out d); object o; Guid id=typeof(IAudioSessionManager2).GUID; if(d.Activate(ref id,23,IntPtr.Zero,out o)!=0) continue; IAudioSessionEnumerator e; if(((IAudioSessionManager2)o).GetSessionEnumerator(out e)!=0) continue; int m; e.GetCount(out m);
      for(int k=0;k<m;k++){ object s; e.GetSession(k,out s); uint p; ((IAudioSessionControl2)s).GetProcessId(out p); if(p!=pid) continue; Guid z=Guid.Empty; var v=(ISimpleAudioVolume)s; v.SetMute(true,ref z); bool q; v.GetMute(out q); if(q) done++; } }
    return done; } }
'@
$end=(Get-Date).AddSeconds($secs)
while((Get-Date) -lt $end){ if(-not (Get-Process -Id $mute -ErrorAction SilentlyContinue)){ 'the program is gone'; exit 1 }; $n=[Mixer]::Mute([uint32]$mute); if($n -gt 0){ "muted ($n)"; exit 0 }; Start-Sleep -Milliseconds 100 }
'no sound seen'; exit 2
