; The core can be in the middle of a download: let it save and stop before its files are replaced or removed.
!macro QUIT_APPLICATION
  ${If} ${FileExists} "$INSTDIR\torrent-client.exe"
    ExecWait '"$INSTDIR\torrent-client.exe" --quit'
  ${EndIf}
!macroend
!macro NSIS_HOOK_PREINSTALL
  !insertmacro QUIT_APPLICATION
  ; The names in here change with every version, so old files would stay for ever.
  RMDir /r "$INSTDIR\ui"
!macroend
!macro NSIS_HOOK_PREUNINSTALL
  !insertmacro QUIT_APPLICATION
  ; "Start together with Windows" from the settings; an update must keep it.
  ${If} $UpdateMode <> 1
    DeleteRegValue HKCU "Software\Microsoft\Windows\CurrentVersion\Run" "Torrent Client"
  ${EndIf}
!macroend
