param([string]$Bundle, [string]$Destination)
$ErrorActionPreference = 'Stop'
$compiler = "$env:windir\Microsoft.NET\Framework64\v4.0.30319\csc.exe"
& $compiler /nologo /target:winexe /platform:x64 "/out:$Destination" "/win32manifest:$PSScriptRoot\setup.manifest" "/resource:$Bundle/Contents/x86_64-win/TrackExit.vst3,plugin" "/resource:$Bundle/Contents/Resources/moduleinfo.json,metadata" "$PSScriptRoot\Setup.cs"
if ($LASTEXITCODE) {
  throw 'Installer compilation failed'
}

