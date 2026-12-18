@echo off
rem rozOS SDK - open a Command Prompt with the kit's programs on PATH
set "ROZOS_SDK=%~dp0"
set "PATH=%~dp0bin;%PATH%"
echo rozOS SDK: %ROZOS_SDK%  (x86_64-rozos-gcc, x86_64-rozos-g++)
echo Example:  cd "%ROZOS_SDK%examples"  then  x86_64-rozos-gcc hello.c -o hello
cmd /k
