# Build on NetBSD 11. INIT_SRC contains the stock sbin/init sources.
INIT_SRC?=/usr/src/sbin/init

all: lispinit lispinit-supervisor

lispinit: init.patch boot.c ${INIT_SRC}/init.c ${INIT_SRC}/Makefile ${INIT_SRC}/pathnames.h
	mkdir -p build
	cp ${INIT_SRC}/init.c ${INIT_SRC}/pathnames.h ${INIT_SRC}/Makefile boot.c build/
	cd build && patch -s -F0 -p0 < ../init.patch && ${MAKE} init
	cp build/init $@

lispinit-supervisor: supervisor.c
	${CC} ${CFLAGS} -Wall -Wextra -Werror -o $@ supervisor.c

install: all
	install -d -m 755 /etc/lispinit /usr/libexec/lispinit
	install -m 644 manager.lisp /usr/libexec/lispinit/
	install -m 555 lispinit-supervisor /usr/libexec/
	install -m 555 lispctl /usr/sbin/
	test -f /etc/lispinit/services.lisp || install -m 644 services.lisp /etc/lispinit/
	install -m 555 lispinit /sbin/lispinit

clean:
	rm -rf build lispinit lispinit-supervisor
