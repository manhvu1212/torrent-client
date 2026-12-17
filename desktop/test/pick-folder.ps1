# Answers the folder dialog of a process: pick-folder.ps1 <process id> <folder>
param([int]$Process, [string]$Folder)
$ErrorActionPreference = 'Stop'
Add-Type -AssemblyName UIAutomationClient, UIAutomationTypes
$ui = [System.Windows.Automation.AutomationElement]
function Find($root, $scope, $property, $value) {
  $root.FindFirst($scope, (New-Object System.Windows.Automation.PropertyCondition($property, $value)))
}
$owned = New-Object System.Windows.Automation.AndCondition(
  (New-Object System.Windows.Automation.PropertyCondition($ui::ProcessIdProperty, $Process)),
  (New-Object System.Windows.Automation.PropertyCondition($ui::ClassNameProperty, '#32770')))
for ($i = 0; $i -lt 50; $i++) {
  $dialog = $ui::RootElement.FindFirst('Descendants', $owned)
  if ($dialog) { break }
  Start-Sleep -Milliseconds 200
}
if (-not $dialog) { throw 'there is no dialog' }
# The same ids in every language: 1152 is the field, 1 the button that accepts.
$edit = Find $dialog 'Descendants' $ui::AutomationIdProperty '1152'
Add-Type -Namespace Win32 -Name Window -MemberDefinition '[DllImport("user32.dll", CharSet = CharSet.Unicode)] public static extern IntPtr SendMessage(IntPtr window, int message, IntPtr w, string text);'
[void][Win32.Window]::SendMessage([IntPtr]$edit.Current.NativeWindowHandle, 12, [IntPtr]::Zero, $Folder) # WM_SETTEXT
$ok = Find $dialog 'Children' $ui::AutomationIdProperty '1'
[void][Win32.Window]::SendMessage([IntPtr]$ok.Current.NativeWindowHandle, 245, [IntPtr]::Zero, $null) # BM_CLICK
