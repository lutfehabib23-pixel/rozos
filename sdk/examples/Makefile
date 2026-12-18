# rozOS SDK examples.  Linux/WSL: source ../rozos-env.sh first;
# Windows: run ..\rozos-env.bat, then use mingw32-make or build each line by hand.
CC  = x86_64-rozos-gcc
CXX = x86_64-rozos-g++

all: hello hello_cpp window glgears

hello: hello.c
	$(CC) -O2 $< -o $@
hello_cpp: hello.cpp
	$(CXX) -O2 $< -o $@
window: window.c
	$(CC) -O2 $< -lrozgfx -lm -o $@
glgears: glgears.c
	$(CC) -O2 $< -lSDL3 -lGL -lrozgfx -lm -o $@

clean:
	rm -f hello hello_cpp window glgears
