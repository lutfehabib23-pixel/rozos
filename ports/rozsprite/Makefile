# rozsprite — rozOS-এর ভেতরে বানানো (লাগে: rozpkg install ffmpeg ncnn gcc):  make ; make install
CC = gcc
CFLAGS = -O2
rozsprite: rozsprite.c
	$(CC) $(CFLAGS) rozsprite.c -lavformat -lavcodec -lswscale -lswresample -lavutil -lncnn -lrozui -lrozgfx -lz -lm -o rozsprite
install: rozsprite
	cp rozsprite /usr/bin/rozsprite
clean:
	rm -f rozsprite
