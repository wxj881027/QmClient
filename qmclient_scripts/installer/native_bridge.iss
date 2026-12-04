; 原生前端通过内核事件接收真实进度；直接运行内核时保留原向导。
[Code]
var
  QmNativeWindow: HWND;
  QmNativeProgress: Integer;

{ 自动更新（更新器带 /QMAUTOUPDATE=1 启动）由更新器负责重启客户端，
  完成页的「立即启动」必须隐藏，否则会和更新器的重启双启动。 }
function QmAutoUpdate: Boolean;
begin
  Result := CompareText(ExpandConstant('{param:QMAUTOUPDATE|0}'), '1') = 0;
end;

procedure InitializeWizard;
begin
  QmNativeWindow := StrToInt64Def(ExpandConstant('{param:QMNATIVEHWND|0}'), 0);
  QmNativeProgress := -1;
  if QmNativeWindow <> 0 then
    PostMessage(QmNativeWindow, $801F, WizardForm.Handle, 0);
end;

procedure CurInstallProgressChanged(CurProgress, MaxProgress: Integer);
var
  Progress: Integer;
begin
  if (QmNativeWindow <> 0) and (MaxProgress > 0) then
  begin
    Progress := (Int64(CurProgress) * 1000) div MaxProgress;
    if Progress <> QmNativeProgress then
    begin
      QmNativeProgress := Progress;
      PostMessage(QmNativeWindow, $8020, Progress, 1000);
    end;
  end;
end;

procedure CancelButtonClick(CurPageID: Integer; var Cancel, Confirm: Boolean);
begin
  if QmNativeWindow <> 0 then
    Confirm := False;
end;

procedure QmUseNativeUninstaller;
var
  Key: String;
  Uninstaller: String;
begin
  Key := 'Software\Microsoft\Windows\CurrentVersion\Uninstall\' + '{' + '{#SetupAppIdGuid}' + '}_is1';
  Uninstaller := ExpandConstant('{app}\QmClient-Uninstaller.exe');
  if not RegWriteStringValue(HKCU, Key, 'UninstallString', '"' + Uninstaller + '"') then
    Log('Could not register the native uninstaller');
  if not RegWriteStringValue(HKCU, Key, 'QuietUninstallString', '"' + Uninstaller + '" /SILENT') then
    Log('Could not register the quiet native uninstaller');
end;

procedure CurStepChanged(CurStep: TSetupStep);
var
  LegacyBackup: String;
begin
  { Inno 在写入自己的卸载登记后可能覆盖 UninstallString；完成阶段再落一次。 }
  if (CurStep = ssPostInstall) or (CurStep = ssDone) then
    QmUseNativeUninstaller;
  { 仅在安装成功退出时清理旧更新器的客户端备份；取消和失败保留原文件。 }
  if CurStep = ssDone then
  begin
    LegacyBackup := ExpandConstant('{app}\DDNet.old');
    if FileExists(LegacyBackup) then
    begin
      if DeleteFile(LegacyBackup) then
        Log('Removed legacy client backup: ' + LegacyBackup)
      else
        Log('Could not remove legacy client backup: ' + LegacyBackup);
    end;
  end;
end;
