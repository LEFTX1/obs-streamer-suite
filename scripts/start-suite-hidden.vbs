Option Explicit

Dim fso, shell, scriptDir, repoRoot, rustBin, serverScript, nodeExe

Set fso = CreateObject("Scripting.FileSystemObject")
Set shell = CreateObject("WScript.Shell")

scriptDir = fso.GetParentFolderName(WScript.ScriptFullName)
repoRoot = fso.GetParentFolderName(scriptDir)
rustBin = fso.BuildPath(repoRoot, "overlay\bin\obs-suite-server.exe")
serverScript = fso.BuildPath(repoRoot, "overlay\server.mjs")

shell.CurrentDirectory = repoRoot

If fso.FileExists(rustBin) Then
  Dim rustExit
  rustExit = shell.Run("""" & rustBin & """", 0, True)
  WScript.Quit rustExit
End If

If Not fso.FileExists(serverScript) Then
  WScript.Quit 1
End If

Function ResolveNodeExecutable(fsObj, shObj)
  Dim candidates, envNode, idx, candidate, pathEnv, dirs, dirPath, testPath
  envNode = shObj.ExpandEnvironmentStrings("%OBS_SUITE_NODE%")
  If envNode <> "" And envNode <> "%OBS_SUITE_NODE%" Then
    If fsObj.FileExists(envNode) Then
      ResolveNodeExecutable = envNode
      Exit Function
    End If
  End If

  candidates = Array( _
    shObj.ExpandEnvironmentStrings("%ProgramFiles%\nodejs\node.exe"), _
    shObj.ExpandEnvironmentStrings("%ProgramFiles(x86)%\nodejs\node.exe"), _
    "C:\nvm4w\nodejs\node.exe", _
    shObj.ExpandEnvironmentStrings("%LOCALAPPDATA%\Programs\nodejs\node.exe"), _
    shObj.ExpandEnvironmentStrings("%APPDATA%\nvm\current\node.exe") _
  )

  For idx = 0 To UBound(candidates)
    candidate = candidates(idx)
    If Left(candidate, 1) <> "%" And fsObj.FileExists(candidate) Then
      ResolveNodeExecutable = candidate
      Exit Function
    End If
  Next

  pathEnv = shObj.ExpandEnvironmentStrings("%PATH%")
  dirs = Split(pathEnv, ";")
  For idx = 0 To UBound(dirs)
    dirPath = Trim(dirs(idx))
    If dirPath <> "" Then
      dirPath = Replace(dirPath, """", "")
      testPath = fsObj.BuildPath(dirPath, "node.exe")
      If fsObj.FileExists(testPath) Then
        ResolveNodeExecutable = testPath
        Exit Function
      End If
    End If
  Next

  ResolveNodeExecutable = "node.exe"
End Function

shell.CurrentDirectory = repoRoot
nodeExe = ResolveNodeExecutable(fso, shell)

Dim exitCode
exitCode = shell.Run("""" & nodeExe & """ """ & serverScript & """", 0, True)
WScript.Quit exitCode
