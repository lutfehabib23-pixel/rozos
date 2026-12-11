# rozClaude — rozOS-এর ভেতরে বানানো:  make  (TCC)   বা   make CC=gcc
CC = tcc
CFLAGS = -O2
rozclaude: rozclaude.c
	$(CC) $(CFLAGS) rozclaude.c -lrozui -lrozgfx -lrozhttp -lbearssl -lm -o rozclaude
install: rozclaude
	cp rozclaude /usr/bin/rozclaude
clean:
	rm -f rozclaude
