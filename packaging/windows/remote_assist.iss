#ifndef RelayHost
  #define RelayHost "203.0.113.10"
#endif
#ifndef RelayPort
  #define RelayPort "7443"
#endif

[Setup]
AppName=Remote Assist
AppVersion=0.1.3
DefaultDirName={autopf}\RemoteAssist
DefaultGroupName=Remote Assist
OutputBaseFilename=RemoteAssistSetup
Compression=lzma2
SolidCompression=yes
PrivilegesRequired=admin
DisableWelcomePage=yes
DisableDirPage=yes
DisableProgramGroupPage=yes
DisableReadyPage=yes
DisableFinishedPage=yes

[Files]
Source: "build-win64\agent\ra_agent.exe"; DestDir: "{app}"; Flags: ignoreversion
Source: "build-win64\dist\*.dll"; DestDir: "{app}"; Flags: ignoreversion skipifsourcedoesntexist
Source: "build-win64\dist\ca.pem"; DestDir: "{app}"; Flags: ignoreversion skipifsourcedoesntexist

[Icons]
Name: "{autodesktop}\Remote Assist"; Filename: "{app}\ra_agent.exe"; Parameters: "--host {#RelayHost} --port {#RelayPort}"; WorkingDir: "{app}"
Name: "{autoprograms}\Remote Assist"; Filename: "{app}\ra_agent.exe"; Parameters: "--host {#RelayHost} --port {#RelayPort}"; WorkingDir: "{app}"
