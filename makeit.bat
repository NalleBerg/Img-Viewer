@echo off
setlocal enabledelayedexpansion

echo Building Img-Viewer... > makeit.log
call :build >> makeit.log 2>&1
set ERR=%errorlevel%

type makeit.log
echo.
if %ERR% neq 0 (
    echo [FAILED] Build failed - see makeit.log
    exit /b %ERR%
)
echo Build OK: Img-Viewer.exe
exit /b 0

:: ---------------------------------------------------------------------------
:build
taskkill /IM Img-Viewer.exe /F >nul 2>&1
echo === [1/4] windres App.rc ===
windres App.rc -O coff -o App_res.o
if %errorlevel% neq 0 exit /b 1

echo === [2/4] compile nanosvg_impl.cpp ===
g++ -c nanosvg_impl.cpp -o nanosvg_impl.o -O2 -DNDEBUG
if %errorlevel% neq 0 exit /b 1

echo === [3/5] compile ImgViewer.cpp ===
g++ -c ImgViewer.cpp -o ImgViewer.o -std=c++17 -O2 -DNDEBUG -DUNICODE -D_UNICODE -municode -Wall -Wextra
if %errorlevel% neq 0 exit /b 1

echo === [4/5] compile FilePicker/filepicker.cpp ===
g++ -c FilePicker\filepicker.cpp -o FilePicker\filepicker.o -std=c++17 -O2 -DNDEBUG -DUNICODE -D_UNICODE -municode -Wall -Wextra
if %errorlevel% neq 0 exit /b 1

echo === [5/5] link (static, portable) ===
g++ ImgViewer.o FilePicker\filepicker.o nanosvg_impl.o App_res.o -o Img-Viewer.exe ^
    -static -static-libgcc -static-libstdc++ -mwindows -municode -s ^
    -lgdiplus -lcomctl32 -lcomdlg32 -lwinspool -lshlwapi -lshell32 -lole32 -loleaut32 -luuid -lgdi32 -luser32 -pthread
if %errorlevel% neq 0 exit /b 1

exit /b 0
