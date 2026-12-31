# libEverything.so: the Everything SDK functions over the Everywhere service's socket.
#   make            builds libEverything.so, the example and the test's programs
#   make install    copies the library and Everything.h under PREFIX (default /usr/local)
CC ?= cc
CFLAGS ?= -O2 -Wall -Wextra
PREFIX ?= /usr/local

PROGRAMS = example check api actions

all: libEverything.so $(PROGRAMS)

libEverything.so: Everything.c Everything.h
	$(CC) $(CFLAGS) -fPIC -shared -o $@ Everything.c

$(PROGRAMS): %: %.c libEverything.so
	$(CC) $(CFLAGS) -o $@ $< -I. -L. -lEverything -Wl,-rpath,'$$ORIGIN'

install: libEverything.so
	install -Dm755 libEverything.so $(DESTDIR)$(PREFIX)/lib/libEverything.so
	install -Dm644 Everything.h $(DESTDIR)$(PREFIX)/include/Everything.h

clean:
	rm -f libEverything.so $(PROGRAMS)
