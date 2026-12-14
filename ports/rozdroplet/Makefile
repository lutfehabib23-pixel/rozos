# rozDroplet — rozOS-এর ভেতরে বানানো:  make  (TCC)   বা   make CC=gcc ; make install
CC = tcc
CFLAGS = -O2
all: rozdropletd rozdroplet
rozdropletd: rozdropletd.c noise.c noise.h proto.h
	$(CC) $(CFLAGS) rozdropletd.c noise.c -lbearssl -lpthread -o rozdropletd
rozdroplet: rozdroplet.c rozdroplet_gui.c rmgfx.c rmgfx.h proto.h
	$(CC) $(CFLAGS) rozdroplet.c rozdroplet_gui.c rmgfx.c -lrozui -lrozgfx -lm -o rozdroplet
install: all
	cp rozdropletd rozdroplet /usr/bin/
clean:
	rm -f rozdropletd rozdroplet
