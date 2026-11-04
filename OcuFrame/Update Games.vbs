' Behind the "Update OcuFrame Games" desktop icon: runs the update with no console window.
' The update explains itself with popups and logs to bin\update-log.txt.
Set fso = CreateObject("Scripting.FileSystemObject")
folder = fso.GetParentFolderName(WScript.ScriptFullName)
CreateObject("WScript.Shell").Run "powershell.exe -NoProfile -ExecutionPolicy Bypass -File """ & folder & "\launcher\ocuframe.ps1"" update", 0, False
