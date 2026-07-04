@echo off
setlocal enabledelayedexpansion
REM ============================================================
REM  install_wer_dumps.bat - 配置 WER LocalDumps 系统级兜底
REM
REM  用法:
REM    install_wer_dumps.bat                 - 配置当前用户(HKCU, 无需管理员)
REM    install_wer_dumps.bat <exe_name>      - 指定 exe 名(默认 MouseRec.exe)
REM    install_wer_dumps.bat <exe_name> off  - 移除配置
REM
REM  效果:
REM    当程序崩溃且自有 crash_handler 未捕获(如栈溢出 filter 失效)时,
REM    Windows Error Reporting 会自动在 DumpFolder 生成 dmp, 作为最后兜底。
REM    DumpType=2 (MiniDumpNormal), DumpCount=10 (最多保留 10 个)
REM ============================================================

set EXENAME=%~1
if "%EXENAME%"=="" set EXENAME=MouseRec.exe
set ACTION=%~2

REM 默认 Dump 目录(可改成其他路径)
set DUMPDIR=D:\CrashDumps

if /i "%ACTION%"=="off" (
    echo [移除] WER LocalDumps 配置: %EXENAME%
    reg delete "HKCU\Software\Microsoft\Windows\Windows Error Reporting\LocalDumps\%EXENAME%" /f 2>nul
    echo [完成] 已移除
    exit /b 0
)

echo [配置] WER LocalDumps: %EXENAME%
echo [Dump 目录] %DUMPDIR%

REM 创建 Dump 目录(如果不存在)
if not exist "%DUMPDIR%" (
    mkdir "%DUMPDIR%" 2>nul
    if errorlevel 1 (
        echo [警告] 无法创建 %DUMPDIR%, 改用 %%TEMP%%
        set DUMPDIR=%TEMP%\CrashDumps
        mkdir "%DUMPDIR%" 2>nul
    )
)

REM 写注册表(HKCU, 无需管理员权限)
set KEY=HKCU\Software\Microsoft\Windows\Windows Error Reporting\LocalDumps\%EXENAME%
reg add "%KEY%" /v DumpFolder /t REG_EXPAND_SZ /d "%DUMPDIR%" /f
reg add "%KEY%" /v DumpType /t REG_DWORD /d 2 /f
reg add "%KEY%" /v DumpCount /t REG_DWORD /d 10 /f

echo.
echo [完成] WER LocalDumps 已配置
echo   注册表: %KEY%
echo   DumpFolder: %DUMPDIR%
echo   DumpType: 2 (MiniDumpNormal)
echo   DumpCount: 10
echo.
echo   当 crash_handler 未捕获崩溃时, 系统会在此目录生成 dmp。
echo   移除: install_wer_dumps.bat %EXENAME% off

endlocal
