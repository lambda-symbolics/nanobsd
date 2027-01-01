# Build and run the userland test of the imt(4) gesture engine.
#
#	make test	build the test program and run it
#	make clean	remove the test program

CC?=		cc
CFLAGS?=	-O2 -g
WARNFLAGS=	-Wall -Wextra -Werror -Wshadow -Wmissing-prototypes \
		-Wstrict-prototypes -Wold-style-definition -Wcast-qual \
		-Wwrite-strings -Wsign-compare -Wpointer-arith

imt_gesture_test: imt_gesture_test.c ../imt_gesture.c ../imt_gesture.h
	${CC} ${CFLAGS} ${WARNFLAGS} -I.. -o imt_gesture_test \
	    imt_gesture_test.c ../imt_gesture.c -lm

test: imt_gesture_test
	./imt_gesture_test

clean:
	rm -f imt_gesture_test
