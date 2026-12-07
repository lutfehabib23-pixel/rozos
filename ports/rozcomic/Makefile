# rozComic — rozOS-এর ভেতরে বানানো:  make  (TCC)   বা   make CC=gcc
CC = tcc
CFLAGS = -O2
rozcomic: rozcomic.c
	$(CC) $(CFLAGS) rozcomic.c -lrozui -lrozgfx -lm -o rozcomic
install: rozcomic
	cp rozcomic /usr/bin/rozcomic
clean:
	rm -f rozcomic
