# rozsaver — rozOS-এর ভেতরে বানানো:  make  (TCC)   বা   make CC=gcc ; make install
CC = tcc
CFLAGS = -O2
rozsaver: rozsaver.c rozwm_proto.h
	$(CC) $(CFLAGS) -I. rozsaver.c -lrozui -lrozgame -lrozgfx -lm -o rozsaver
install: rozsaver
	cp rozsaver /usr/bin/rozsaver
clean:
	rm -f rozsaver
