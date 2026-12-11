# rozTube — rozOS-এর ভেতরে বানানো:  make  (TCC)   বা   make CC=gcc
CC = tcc
CFLAGS = -O2
roztube: roztube.c
	$(CC) $(CFLAGS) roztube.c -lrozui -lrozgfx -lrozhttp -lbearssl -lm -o roztube
install: roztube
	cp roztube /usr/bin/roztube
clean:
	rm -f roztube
