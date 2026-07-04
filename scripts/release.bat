@echo off
setlocal enabledelayedexpansion

:: MouseRec release script
:: Usage: scripts\release.bat v0.2.0 "release notes"
::
:: Flow:
::   1) validate version format + tag exists + working tree clean
::   2) cmake --build Release + archive_symbols
::   3) pack MouseRec-<ver>.zip + compute SHA256
::   4) gh release create upload zip asset
::   5) update releases/latest.json and push to main
::
:: Prereq: gh logged in, on main branch, tag already pushed.

set VER=%~1
set NOTES=%~2
if "%VER%"=="" (
    echo Usage: scripts\release.bat v0.2.0 "release notes"
    exit /b 1
)
if "%NOTES%"=="" set NOTES=MouseRec %VER%

:: 1) version format check
echo [release] checking version: [%VER%]
echo %VER%| findstr /r "^v[0-9][0-9]*\.[0-9][0-9]*\.[0-9][0-9]*$" >nul
if errorlevel 1 (
    echo [release] ERROR: bad version format, expected vX.Y.Z
    exit /b 2
)

:: tag must exist
git describe --tags --exact-match %VER% >nul 2>&1
if errorlevel 1 (
    echo [release] ERROR: tag %VER% not found, run: git tag %VER% ^&^& git push origin %VER%
    exit /b 3
)

:: working tree must be clean
for /f %%i in ('git status --porcelain ^| find /c /v ""') do set DIRTY=%%i
if not "%DIRTY%"=="0" (
    echo [release] ERROR: working tree dirty, commit first
    git status --short
    exit /b 4
)

:: 2) build
echo [release] building Release...
cmake --build build --config Release
if errorlevel 1 (
    echo [release] ERROR: build failed
    exit /b 5
)

echo [release] archiving symbols...
cmake --build build --target archive_symbols --config Release
if errorlevel 1 (
    echo [release] WARNING: archive_symbols failed, continuing
)

:: 3) pack
set STAGE=dist\%VER%
if exist %STAGE% rmdir /s /q %STAGE%
mkdir %STAGE%
copy build\Release\MouseRec.exe %STAGE%\ >nul
if not exist %STAGE%\MouseRec.exe (
    echo [release] ERROR: MouseRec.exe not found
    exit /b 6
)

set ZIP=%STAGE%\MouseRec-%VER%.zip
powershell -NoProfile -Command "Compress-Archive -Path '%STAGE%\MouseRec.exe' -DestinationPath '%ZIP%' -Force"
if not exist %ZIP% (
    echo [release] ERROR: zip failed
    exit /b 7
)

for /f %%i in ('powershell -NoProfile -Command "(Get-FileHash '%ZIP%' -Algorithm SHA256).Hash"') do set SHA=%%i
for /f %%i in ('powershell -NoProfile -Command "(Get-Item '%ZIP%').Length"') do set SIZE=%%i
echo [release] SHA256: %SHA%
echo [release] Size:   %SIZE%

:: 4) upload to GitHub Release
echo [release] creating GitHub Release...
gh release create %VER% %ZIP% --title %VER% --notes %NOTES%
if errorlevel 1 (
    echo [release] ERROR: gh release create failed
    exit /b 8
)

:: 5) update manifest
set REPO_URL=https://github.com/siciyuan404/MouseRec/releases/download/%VER%/MouseRec-%VER%.zip
for /f "delims=" %%i in ('powershell -NoProfile -Command "Get-Date -Format 'yyyy-MM-ddTHH:mm:ssZ'") do set NOW=%%i

set MANIFEST=releases\latest.json
if not exist releases mkdir releases

powershell -NoProfile -Command "$obj = [ordered]@{ version='%VER%'; pub_date='%NOW%'; notes='%NOTES%'; url='%REPO_URL%'; sha256='%SHA%'; size=%SIZE%; min_runtime_version='v0.1.0' }; $obj | ConvertTo-Json -Compress | Set-Content -Path '%MANIFEST%' -Encoding utf8"
if errorlevel 1 (
    echo [release] ERROR: manifest write failed
    exit /b 9
)

git add %MANIFEST%
git commit -m "release: %VER%"
if errorlevel 1 (
    echo [release] WARNING: commit failed (maybe no changes)
)
git push origin main
if errorlevel 1 (
    echo [release] ERROR: push manifest failed
    exit /b 10
)

echo.
echo [release] done: %VER%
echo   Release:  https://github.com/siciyuan404/MouseRec/releases/tag/%VER%
echo   Manifest: https://raw.githubusercontent.com/siciyuan404/MouseRec/main/releases/latest.json
exit /b 0
