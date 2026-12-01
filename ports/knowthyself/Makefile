# Know Thyself — rozOS-এর ভেতরে বানানো:  make  (TCC)   বা   make CC=gcc
CC = tcc
CFLAGS = -O2
knowthyself: knowthyself.c
	$(CC) $(CFLAGS) knowthyself.c -lrozui -lrozgfx -lm -o knowthyself
install: knowthyself
	cp knowthyself /usr/bin/knowthyself
clean:
	rm -f knowthyself
