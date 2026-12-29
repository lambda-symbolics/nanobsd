# Build on the laptop: make; modload ./acpiprobe.kmod; dmesg | grep acpiprobe;
# modunload acpiprobe
S=	/usr/src/sys
.include "${S}/modules/Makefile.inc"

KMOD=	acpiprobe
SRCS=	acpiprobe.c

.include <bsd.kmodule.mk>
