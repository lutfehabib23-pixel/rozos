# rozOS SDK examples.  Linux/WSL: source ../rozos-env.sh first;
# Windows: run ..\rozos-env.bat, then use mingw32-make or build each line by hand.
CC  = x86_64-rozos-gcc
CXX = x86_64-rozos-g++

all: hello hello_cpp window glgears w32test wintool wingame

hello: hello.c
	$(CC) -O2 $< -o $@
hello_cpp: hello.cpp
	$(CXX) -O2 $< -o $@
window: window.c
	$(CC) -O2 $< -lrozgfx -lm -o $@
glgears: glgears.c
	$(CC) -O2 $< -lSDL3 -lGL -lrozgfx -lm -o $@

w32test: w32test.c
	$(CC) -O2 $< -lrozwin32 -o $@
wintool: wintool.c
	$(CC) -O2 $< -lrozwin32 -o $@
wingame: wingame.c
	$(CC) -O2 $< -lSDL3 -lGL -lrozwin32 -lrozgfx -lm -o $@

# Windows .exe + rozOS program together (Windows kit):  rozos-build wingame.c
clean:
	rm -f hello hello_cpp window glgears w32test wintool wingame *.exe SDL3.dll
