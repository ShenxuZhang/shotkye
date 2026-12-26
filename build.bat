REM SPDX-License-Identifier: LicenseRef-MITNC-1.1
REM Rights-Reserved: TDM reserved under EU 2019/790 Art. 4(3), subject to LICENSE
@echo off
setlocal
set "DIR=%~dp0"
if "%DIR:~-1%"=="\" set "DIR=%DIR:~0,-1%"
if exist "%DIR%\ShotKey.exe" "%DIR%\ShotKey.exe" --exit
ping -n 2 127.0.0.1 >nul
windres -I"%DIR%" -i "%DIR%\resource.rc" -o "%DIR%\resource.o" || exit /b 1
g++ -std=c++17 -O2 -Wno-unknown-pragmas -municode -mwindows "%DIR%\main.cpp" "%DIR%\resource.o" -o "%DIR%\ShotKey.exe" -static -static-libgcc -static-libstdc++ -lgdiplus -ldwmapi -lshell32 -lcomdlg32 -lcomctl32 -lole32 -luuid -lshcore -limm32 -ladvapi32 || exit /b 1
echo Built %DIR%\ShotKey.exe
