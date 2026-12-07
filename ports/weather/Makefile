# rozWeather — rozOS-এর ভেতরে বানানো:  make  (TCC)   বা   make CC=gcc
CC = tcc
CFLAGS = -O2
weather: weather.c
	$(CC) $(CFLAGS) weather.c -lrozui -lrozgfx -lrozhttp -lbearssl -lm -o weather
install: weather
	cp weather /usr/bin/weather
clean:
	rm -f weather
