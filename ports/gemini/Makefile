# Gemini — rozOS-এর ভেতরে বানানো:  make  (TCC)   বা   make CC=gcc
CC = tcc
CFLAGS = -O2
gemini: gemini.c
	$(CC) $(CFLAGS) gemini.c -lrozui -lrozgfx -lrozhttp -lbearssl -lm -o gemini
install: gemini
	cp gemini /usr/bin/gemini
clean:
	rm -f gemini
