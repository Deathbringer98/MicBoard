@echo off
setlocal
cd /d "%~dp0"
if not exist build mkdir build
if not exist dist mkdir dist
windres -I res res\app.rc -O coff -o build\app.res || exit /b 1
g++ -std=c++17 -O2 -municode -mwindows -static -Wall -o dist\MicBoard.exe src\main.cpp src\audio.cpp build\app.res -lole32 -lmfplat -lmfreadwrite -lmfuuid -luuid -lcomctl32 -lcomdlg32 -lavrt -lshell32 -lwinmm || exit /b 1
echo Built dist\MicBoard.exe
