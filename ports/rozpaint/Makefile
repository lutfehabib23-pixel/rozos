# rozPaint — rozOS-এর ভেতরে বানানো:  make  (TCC)   বা   make CC=gcc
CC = tcc
CFLAGS = -O2
rozpaint: rozpaint.c
	$(CC) $(CFLAGS) rozpaint.c -lrozui -lrozgfx -lm -o rozpaint
install: rozpaint
	cp rozpaint /usr/bin/rozpaint
clean:
	rm -f rozpaint
