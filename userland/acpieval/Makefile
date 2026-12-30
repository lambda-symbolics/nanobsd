# Build on the laptop: make; modload -s names='\PSPR' ./acpieval.kmod;
# dmesg | grep acpieval; modunload acpieval
S=	/usr/src/sys
.include "${S}/modules/Makefile.inc"

KMOD=	acpieval
SRCS=	acpieval.c

.include <bsd.kmodule.mk>
