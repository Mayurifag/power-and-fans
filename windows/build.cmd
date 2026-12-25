@echo off
setlocal
set "flags=-std=c23 -Wall -Wextra -Wpedantic -Wconversion -Wshadow -Wformat=2 -Werror -Wstrict-prototypes -Wmissing-prototypes -Wcast-qual -Wundef -Wvla -Wwrite-strings -Wfloat-equal"
gcc %flags% -O2 -fanalyzer -c "%~dp0energy.c" -o NUL || exit /b 1
gcc %flags% -O3 -flto -static -fstack-protector-strong "%~dp0energy.c" -o "%~dp0energy.exe" -lpowrprof -lwbemuuid -lole32 -loleaut32 -luuid
