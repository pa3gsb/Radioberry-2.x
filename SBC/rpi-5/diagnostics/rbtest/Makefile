## rbtest - bouwen op de Raspberry Pi 5 zelf (geen extra libraries nodig)

VERSION ?= 0.7.0
CC      ?= gcc
CFLAGS  ?= -O2 -g
CFLAGS  += -std=gnu11 -Wall -Wextra -DRBTEST_VERSION=\"$(VERSION)\"
PREFIX  ?= /usr/local

SRC = src/main.c src/hal_rpi5.c src/fpga_load.c src/layers.c src/layers_p2.c src/layers_p3.c src/layers_p4.c src/layers_p5.c src/layers_p6.c src/report.c src/monitor.c src/sysinfo.c
OBJ = $(SRC:.c=.o)

all: rbtest

rbtest: $(OBJ)
	$(CC) $(CFLAGS) -o $@ $(OBJ) -lm

src/%.o: src/%.c src/*.h
	$(CC) $(CFLAGS) -c -o $@ $<

install: rbtest
	install -D -m 755 rbtest $(DESTDIR)$(PREFIX)/bin/rbtest
	install -d $(DESTDIR)$(PREFIX)/share/rbtest/images
	-install -m 644 images/*.rbf $(DESTDIR)$(PREFIX)/share/rbtest/images/

clean:
	rm -f rbtest $(OBJ)

.PHONY: all install clean
