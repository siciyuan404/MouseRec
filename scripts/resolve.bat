@echo off
setlocal enabledelayedexpansion
REM ============================================================
REM  resolve.bat - 崩溃地址/dmp 反查脚本
REM
REM  用法:
REM    resolve.bat <crash.dmp>
REM        分析 dmp 文件, 自动显示调用栈 + 异常信息 + 源码行号
REM
REM    resolve.bat <address_hex> <exe_or_dll>
REM        反查地址(如 0x0001A2B4)在模块中对应的函数名/源码行
REM
REM  依赖: cdb.exe (Windows Debugging Tools)
REM    下载: https://learn.microsoft.com/windows-hardware/drivers/debugger/
REM
REM  符号路径: 优先查 symbols\ 目录, 再查微软符号服务器(系统 DLL)
REM ============================================================

set ARG1=%~1
set ARG2=%~2

if "%ARG1%"=="" (
    echo 用法:
    echo   resolve.bat ^<crash.dmp^>
    echo   resolve.bat ^<address_hex^> ^<exe_path^>
    exit /b 1
)

REM ===== 查找 cdb.exe =====
set CDB=
REM 1. 先看 PATH 里有没有
for %%P in ("cdb") do (
    where /q cdb 2>nul && set CDB=cdb
)
REM 2. 常见安装位置
if "!CDB!"=="" (
    for %%P in (
        "%ProgramFiles%\Windows Kits\10\Debuggers\x64\cdb.exe"
        "%ProgramFiles(x86)%\Windows Kits\10\Debuggers\x64\cdb.exe"
        "%ProgramFiles%\Windows Kits\10\Debuggers\x86\cdb.exe"
        "%ProgramFiles(x86)%\Windows Kits\10\Debuggers\x86\cdb.exe"
    ) do (
        if exist %%P (
            set CDB=%%~P
        )
    )
)
if "!CDB!"=="" (
    echo [错误] 未找到 cdb.exe
    echo   请安装 Windows Debugging Tools:
    echo   https://learn.microsoft.com/windows-hardware/drivers/debugger/
    exit /b 1
)

REM ===== 符号路径 =====
REM 本工程 symbols 目录 + 微软符号服务器缓存(系统 DLL 调用栈需要)
set SYMPATH=f:\git\meow5lu\symbols;srv*C:\Symbols*https://msdl.microsoft.com/download/symbols

REM ===== 模式判断 =====
if "%ARG2%"=="" (
    REM ===== 模式1: 分析 dmp 文件 =====
    if not exist "%ARG1%" (
        echo [错误] 文件不存在: %ARG1%
        exit /b 1
    )
    echo ============================================================
    echo [分析 dmp]  %ARG1%
    echo [调试器]    !CDB!
    echo [符号路径]  %SYMPATH%
    echo ============================================================
    REM !analyze -v: 自动分析异常
    REM kb 30: 显示调用栈 30 帧
    REM .ecxr: 切换到异常上下文(更准确的栈)
    REM q: 退出
    "!CDB!" -z "%ARG1%" -c "!analyze -v; .ecxr; kb 30; q" -y "%SYMPATH%" -logo "resolve_output.txt"
    echo.
    echo [完成] 详细输出已保存到 resolve_output.txt
) else (
    REM ===== 模式2: 地址反查 =====
    echo ============================================================
    echo [反查地址]  %ARG1%
    echo [目标模块]  %ARG2%
    echo [符号路径]  %SYMPATH%
    echo ============================================================
    REM ln: 查找地址最近的符号
    "!CDB!" -z "%ARG2%" -c "ln %ARG1%; q" -y "%SYMPATH%"
)

endlocal
