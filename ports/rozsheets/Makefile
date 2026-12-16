# rozsheets — build inside rozOS:  make  (TCC)   or   make CC=gcc
CC = tcc
CFLAGS = -O2
rozsheets: rozsheets.c
	$(CC) $(CFLAGS) rozsheets.c -lrozui -lrozgfx -lz -lm -o rozsheets
install: rozsheets
	cp rozsheets /usr/bin/rozsheets
clean:
	rm -f rozsheets
