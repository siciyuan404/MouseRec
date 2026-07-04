@echo off
setlocal enabledelayedexpansion
REM ============================================================
REM  enable_appverifier.bat - 启用 Application Verifier + PageHeap
REM
REM  用法:
REM    enable_appverifier.bat <exe_path>        - 启用 PageHeap + 基础检测
REM    enable_appverifier.bat <exe_path> off    - 关闭所有检测
REM
REM  依赖: gflags.exe (Windows Debugging Tools)
REM
REM  效果:
REM    - PageHeap: 每个堆分配单独占页, 越界/UAF 立即崩在现场
REM    - AppVerifier 基础项: 检测句柄泄漏、锁错误、堆破坏等
REM    崩溃时由 Step 2 的 crash_handler 捕获, 生成 dmp
REM ============================================================

set EXE=%~1
set ACTION=%~2

if "%EXE%"=="" (
    echo 用法:
    echo   enable_appverifier.bat ^<exe_path^>        启用 PageHeap + 基础检测
    echo   enable_appverifier.bat ^<exe_path^> off    关闭所有检测
    exit /b 1
)

if not exist "%EXE%" (
    echo [错误] 文件不存在: %EXE%
    exit /b 1
)

REM ===== 查找 gflags.exe =====
set GFLAGS=
where /q gflags 2>nul && set GFLAGS=gflags
if "!GFLAGS!"=="" (
    for %%P in (
        "%ProgramFiles%\Windows Kits\10\Debuggers\x64\gflags.exe"
        "%ProgramFiles(x86)%\Windows Kits\10\Debuggers\x64\gflags.exe"
        "%ProgramFiles%\Windows Kits\10\Debuggers\x86\gflags.exe"
        "%ProgramFiles(x86)%\Windows Kits\10\Debuggers\x86\gflags.exe"
    ) do (
        if exist %%P set GFLAGS=%%~P
    )
)
if "!GFLAGS!"=="" (
    echo [错误] 未找到 gflags.exe
    echo   请安装 Windows Debugging Tools:
    echo   https://learn.microsoft.com/windows-hardware/drivers/debugger/
    exit /b 1
)

if /i "%ACTION%"=="off" (
    echo [关闭] 移除 %EXE% 的所有 AppVerifier/PageHeap 检测
    "!GFLAGS!" /p /disable "%EXE%"
    "!GFLAGS!" /disable "%EXE%"
    echo [完成] 已关闭
) else (
    echo [启用] 为 %EXE% 启用 PageHeap + 基础检测
    REM PageHeap: /full 表示满页检查(每个分配单独占页, 越界立即崩)
    "!GFLAGS!" /p /enable "%EXE%" /full
    REM 基础检测项(0x81F = Heaps | Handles | Locks | TLS | DangerousAPIs |堆泄漏检测)
    "!GFLAGS!" +sls +dse +dhp +htg +hpc +htc +dic +dil +eot +cfd +fll +fls "%EXE%"
    echo.
    echo [完成] PageHeap + 基础检测已启用
    echo   堆越界/UAF 将立即崩在现场(而非几小时后)
    echo   崩溃时由 crash_handler 生成 dmp
    echo.
    echo   查看当前设置: gflags /p
    echo   关闭: enable_appverifier.bat "%EXE%" off
    echo.
    echo   注意: PageHeap 会显著增加内存占用, 仅用于开发期排查!
)

endlocal
