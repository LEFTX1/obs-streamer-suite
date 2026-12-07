Option Explicit

Dim fso, shell, scriptDir, ps1Path, argStr, idx, a

Set fso = CreateObject("Scripting.FileSystemObject")
Set shell = CreateObject("WScript.Shell")

scriptDir = fso.GetParentFolderName(WScript.ScriptFullName)
ps1Path = fso.BuildPath(scriptDir, "launch-companion-screen.ps1")

If Not fso.FileExists(ps1Path) Then
  WScript.Quit 1
End If

argStr = ""
For idx = 0 To WScript.Arguments.Count - 1
  a = WScript.Arguments(idx)
  If InStr(a, " ") > 0 Or InStr(a, """") > 0 Then
    a = """" & Replace(a, """", "\""") & """"
  End If
  argStr = argStr & " " & a
Next

shell.CurrentDirectory = fso.GetParentFolderName(scriptDir)
shell.Run "powershell.exe -NoProfile -ExecutionPolicy Bypass -WindowStyle Hidden -File """ & ps1Path & """" & argStr, 0, False
WScript.Quit 0
