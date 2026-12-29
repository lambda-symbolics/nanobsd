# Build on the laptop: make; modload ./brnsprobe.kmod; modunload brnsprobe
S=	/usr/src/sys
.include "${S}/modules/Makefile.inc"

KMOD=	brnsprobe
SRCS=	brnsprobe.c

.include <bsd.kmodule.mk>
