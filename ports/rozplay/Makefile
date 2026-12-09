# rozplay — rozOS-এর ভেতরে বানানো:  make   (gcc; আগে rozpkg install ffmpeg binutils gcc)
CC = gcc
CFLAGS = -O2
LIBS = -lavformat -lavcodec -lswscale -lswresample -lavutil -lrozui -lrozgfx -lz -lm
rozplay: rozplay.c
	$(CC) $(CFLAGS) rozplay.c $(LIBS) -o rozplay
install: rozplay
	cp rozplay /usr/bin/rozplay
clean:
	rm -f rozplay
