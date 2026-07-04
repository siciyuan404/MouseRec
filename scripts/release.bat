@echo off
setlocal enabledelayedexpansion

:: MouseRec 发布脚本
:: 用法: scripts\release.bat v0.2.0 "修复 F7 闪退 + 倒转花屏"
::
:: 流程:
::   1) 校验版本号格式 + tag 已打且工作区干净
::   2) cmake --build Release + archive_symbols
::   3) 打包 MouseRec-<ver>.zip + 计算 SHA256
::   4) gh release create 上传 zip 资产
::   5) 更新 releases/latest.json 并提交到 main 分支
::
:: 前置: gh 已登录, 当前在 main 分支, 已打 git tag

set VER=%~1
set NOTES=%~2
if "%VER%"=="" (
    echo Usage: scripts\release.bat v0.2.0 "release notes"
    exit /b 1
)
if "%NOTES%"=="" set NOTES=MouseRec %VER%

:: 1) 版本号格式校验
echo %VER% | findstr /r "^v[0-9][0-9]*\.[0-9][0-9]*\.[0-9][0-9]*$" >nul
if errorlevel 1 (
    echo [release] ERROR: 版本号格式错误, 应为 vX.Y.Z
    exit /b 2
)

:: 工作区必须干净
git describe --tags --exact-match %VER% >nul 2>&1
if errorlevel 1 (
    echo [release] ERROR: tag %VER% 未找到, 请先 git tag %VER% && git push origin %VER%
    exit /b 3
)
for /f %%i in ('git status --porcelain ^| find /c /v ""') do set DIRTY=%%i
if not "%DIRTY%"=="0" (
    echo [release] ERROR: 工作区不干净, 请先 commit
    git status --short
    exit /b 4
)

:: 2) 构建
echo [release] 构建 Release...
cmake --build build --config Release
if errorlevel 1 (
    echo [release] ERROR: 构建失败
    exit /b 5
)

echo [release] 归档符号...
cmake --build build --target archive_symbols --config Release
if errorlevel 1 (
    echo [release] WARNING: 符号归档失败, 继续
)

:: 3) 打包
set STAGE=dist\%VER%
if exist %STAGE% rmdir /s /q %STAGE%
mkdir %STAGE%
copy build\Release\MouseRec.exe %STAGE%\ >nul
if not exist %STAGE%\MouseRec.exe (
    echo [release] ERROR: MouseRec.exe 未找到
    exit /b 6
)

set ZIP=%STAGE%\MouseRec-%VER%.zip
powershell -NoProfile -Command "Compress-Archive -Path '%STAGE%\MouseRec.exe' -DestinationPath '%ZIP%' -Force"
if not exist %ZIP% (
    echo [release] ERROR: 打包失败
    exit /b 7
)

for /f %%i in ('powershell -NoProfile -Command "(Get-FileHash '%ZIP%' -Algorithm SHA256).Hash"') do set SHA=%%i
for /f %%i in ('powershell -NoProfile -Command "(Get-Item '%ZIP%').Length"') do set SIZE=%%i
echo [release] SHA256: %SHA%
echo [release] Size:   %SIZE%

:: 4) 上传 GitHub Release
echo [release] 创建 GitHub Release...
gh release create %VER% %ZIP% --title %VER% --notes %NOTES%
if errorlevel 1 (
    echo [release] ERROR: gh release create 失败
    exit /b 8
)

:: 5) 更新 manifest
set REPO_URL=https://github.com/siciyuan404/MouseRec/releases/download/%VER%/MouseRec-%VER%.zip
for /f "delims=" %%i in ('powershell -NoProfile -Command "Get-Date -Format 'yyyy-MM-ddTHH:mm:ssZ'") do set NOW=%%i

set MANIFEST=releases\latest.json
if not exist releases mkdir releases

:: 用 PowerShell 生成 JSON (避免 batch 转义地狱)
powershell -NoProfile -Command "$obj = [ordered]@{ version='%VER%'; pub_date='%NOW%'; notes='%NOTES%'; url='%REPO_URL%'; sha256='%SHA%'; size=%SIZE%; min_runtime_version='v0.1.0' }; $obj | ConvertTo-Json -Compress | Set-Content -Path '%MANIFEST%' -Encoding utf8"
if errorlevel 1 (
    echo [release] ERROR: manifest 写入失败
    exit /b 9
)

git add %MANIFEST%
git commit -m "release: %VER%"
if errorlevel 1 (
    echo [release] WARNING: commit 失败 (可能无变更)
)
git push origin main
if errorlevel 1 (
    echo [release] ERROR: push manifest 失败
    exit /b 10
)

echo.
echo [release] 完成: %VER%
echo   Release: https://github.com/siciyuan404/MouseRec/releases/tag/%VER%
echo   Manifest: https://raw.githubusercontent.com/siciyuan404/MouseRec/main/releases/latest.json
exit /b 0
