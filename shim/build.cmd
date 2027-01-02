@echo off
rem Build cvc_ue.dll and cvc_ue_report, then stage them into the plugin.
rem
rem   shim\build.cmd DEPS_PREFIX [DOCUMENTS_DIR [LIBCVC_VERSION]]
rem
rem DEPS_PREFIX: a cvcpkg prefix holding libcvc (and cmake + ninja, or have them on PATH), e.g.
rem   cvcpkg install libcvc cmake ninja --prefix C:\src\ariadne-unreal-deps
rem DOCUMENTS_DIR (optional): libcvc's examples\ariadne\documents, for ctest's nav document runs.
rem LIBCVC_VERSION (optional): the libcvc to ask for in place of 4.0.25: 4.0.24, for one built from
rem   libcvc's master before its version went up.
rem
rem MSVC comes from Visual Studio 2022 (vswhere finds it).
setlocal
if "%~1"=="" (
  echo usage: %~nx0 DEPS_PREFIX [DOCUMENTS_DIR [LIBCVC_VERSION]]
  exit /b 2
)
set "DEPS=%~f1"
set "DOCS=%~2"
set "LIBCVC=%~3"
set "HERE=%~dp0"
set "VSWHERE=%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe"
for /f "usebackq delims=" %%i in (`"%VSWHERE%" -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath`) do set "VSDIR=%%i"
if not defined VSDIR (
  echo no Visual Studio with the C++ tools found
  exit /b 1
)
call "%VSDIR%\VC\Auxiliary\Build\vcvars64.bat" >nul || exit /b 1
set "PATH=%DEPS%\bin;%PATH%"
set "DOCARG="
if not "%DOCS%"=="" set "DOCARG=-DCVC_UE_DOCUMENTS_DIR=%DOCS%"
set "VERARG="
if not "%LIBCVC%"=="" set "VERARG=-DCVC_UE_LIBCVC_VERSION=%LIBCVC%"
cmake -S "%HERE%." -B "%HERE%build" -G Ninja -DCMAKE_BUILD_TYPE=Release ^
  "-DCMAKE_PREFIX_PATH=%DEPS%" %DOCARG% %VERARG% || exit /b 1
cmake --build "%HERE%build" || exit /b 1
cmake --install "%HERE%build" || exit /b 1
