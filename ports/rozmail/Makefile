# rozmail — rozOS-এর ভেতরে বানানো:  make  (TCC)   বা   make CC=gcc
CC = tcc
CFLAGS = -O2
rozmail: rozmail.c mailcore.c mailcore.h rmgfx.c rmgfx.h calendar.c calendar.h
	$(CC) $(CFLAGS) rozmail.c mailcore.c rmgfx.c calendar.c -lrozui -lrozgfx -lrozhttp -lbearssl -lm -o rozmail
install: rozmail
	cp rozmail /usr/bin/rozmail
clean:
	rm -f rozmail
