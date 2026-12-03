@echo off
rem Build Release for both x86 and x64. Output: bin\Release
setlocal
set MSBUILD=msbuild
where msbuild >nul 2>nul
if errorlevel 1 (
  for /f "usebackq tokens=*" %%i in (`"%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe" -latest -prerelease -requires Microsoft.Component.MSBuild -find MSBuild\**\Bin\MSBuild.exe`) do set MSBUILD="%%i"
)
set CFG=%1
if "%CFG%"=="" set CFG=Release
%MSBUILD% "%~dp0mqm.sln" /m /nologo /v:m /p:Configuration=%CFG% /p:Platform=x86
if errorlevel 1 exit /b 1
%MSBUILD% "%~dp0mqm.sln" /m /nologo /v:m /p:Configuration=%CFG% /p:Platform=x64
if errorlevel 1 exit /b 1
echo.
echo Done: %~dp0bin\%CFG%
