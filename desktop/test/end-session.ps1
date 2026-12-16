# Sends WM_ENDSESSION, what Windows sends at a shutdown, to the hidden window of one torrent-core process only.
param([Parameter(Mandatory)][uint32]$CoreId)
Add-Type -Namespace W -Name U -MemberDefinition @'
[DllImport("user32.dll", CharSet = CharSet.Unicode)] public static extern IntPtr FindWindowEx(IntPtr parent, IntPtr after, string name, string title);
[DllImport("user32.dll")] public static extern uint GetWindowThreadProcessId(IntPtr window, out uint process);
[DllImport("user32.dll")] public static extern IntPtr SendMessage(IntPtr window, uint message, IntPtr w, IntPtr l);
'@
$window = [IntPtr]::Zero
while ($true) {
  $window = [W.U]::FindWindowEx([IntPtr]::Zero, $window, 'torrent-core-session', [NullString]::Value)
  if ($window -eq [IntPtr]::Zero) { throw "process $CoreId has no session window" }
  [uint32]$process = 0
  [void][W.U]::GetWindowThreadProcessId($window, [ref]$process)
  if ($process -eq $CoreId) { break }
}
[void][W.U]::SendMessage($window, 0x16, [IntPtr]1, [IntPtr]::Zero)
