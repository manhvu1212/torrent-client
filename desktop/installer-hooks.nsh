; The core can be in the middle of a download: let it save and stop before its files are replaced or removed.
!macro QUIT_APPLICATION
  ${If} ${FileExists} "$INSTDIR\torrent-client.exe"
    ExecWait '"$INSTDIR\torrent-client.exe" --quit'
  ${EndIf}
!macroend
!macro NSIS_HOOK_PREINSTALL
  !insertmacro QUIT_APPLICATION
!macroend
!macro NSIS_HOOK_PREUNINSTALL
  !insertmacro QUIT_APPLICATION
!macroend
