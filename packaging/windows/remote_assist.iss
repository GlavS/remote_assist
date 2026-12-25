[Setup]
AppName=Remote Assist
AppVersion=0.1.0
DefaultDirName={autopf}\RemoteAssist
DefaultGroupName=Remote Assist
OutputBaseFilename=RemoteAssistSetup
Compression=lzma2
SolidCompression=yes
PrivilegesRequired=admin

[Files]
Source: "build-win64\agent\ra_agent.exe"; DestDir: "{app}"; Flags: ignoreversion
Source: "build-win64\dist\*.dll"; DestDir: "{app}"; Flags: ignoreversion skipifsourcedoesntexist
Source: "build-win64\dist\ca.pem"; DestDir: "{app}"; Flags: ignoreversion skipifsourcedoesntexist


[Registry]
Root: HKCR; Subkey: "remotehelper"; ValueType: string; ValueName: ""; ValueData: "URL:Remote Assist Protocol"; Flags: uninsdeletekey
Root: HKCR; Subkey: "remotehelper"; ValueType: string; ValueName: "URL Protocol"; ValueData: ""; Flags: uninsdeletekey
Root: HKCR; Subkey: "remotehelper\shell\open\command"; ValueType: string; ValueName: ""; ValueData: """{app}\ra_agent.exe"" ""%1"""; Flags: uninsdeletekey
