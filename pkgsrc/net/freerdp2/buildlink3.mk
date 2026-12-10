# $NetBSD: buildlink3.mk,v 1.2 2021/05/03 18:58:53 jdolecek Exp $

BUILDLINK_TREE+=	freerdp2

.if !defined(FREERDP2_BUILDLINK3_MK)
FREERDP2_BUILDLINK3_MK:=

BUILDLINK_API_DEPENDS.freerdp2+=	freerdp2>=2.3.2
BUILDLINK_PKGSRCDIR.freerdp2?=		../../net/freerdp2
# LISPBSD: the WinPR2 CMake targets check that these programs exist.
BUILDLINK_FILES.freerdp2+=		bin/winpr-hash bin/winpr-makecert
.endif	# FREERDP2_BUILDLINK3_MK

BUILDLINK_TREE+=	-freerdp2
