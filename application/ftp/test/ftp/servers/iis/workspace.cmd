@echo off
rem workspace.cmd NAME: wipes what earlier tests left and gives the next one a fresh copy of the fixtures.
setlocal
set "root=C:\nui-sftp-iis"
set "directory=%root%\ftp\workspaces\%~1"
if "%~1"=="" exit /b 2
for /d %%d in ("%root%\ftp\workspaces\*") do rd /s /q "\\?\%%~fd"
robocopy "%root%\fixtures" "%directory%" /E /SL /COPY:DAT /DCOPY:DAT /NFL /NDL /NJH /NJS /NP >nul
if errorlevel 8 exit /b 1
icacls "%directory%\unreadable.txt" /deny ftptest:(RD) >nul || exit /b 1
icacls "%directory%\unwritable" /deny ftptest:(OI)(CI)(WD,AD,DC,DE) >nul || exit /b 1
