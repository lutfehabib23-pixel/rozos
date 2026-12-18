@echo off
rem rozOS SDK - open a Command Prompt with the kit's programs on PATH
set "ROZOS_SDK=%~dp0"
rem kit\bin first (x86_64-rozos-gcc, rozos-build); Windows gcc (w64devkit) last, so Windows' own commands stay first
set "PATH=%~dp0bin;%PATH%;%~dp0windows\w64devkit\bin"
echo rozOS SDK: %ROZOS_SDK%  (x86_64-rozos-gcc, x86_64-rozos-g++)
echo Example:  cd "%ROZOS_SDK%examples"  then  rozos-build wingame.c --run
echo           (wingame.exe for Windows + wingame for rozOS)
cmd /k
