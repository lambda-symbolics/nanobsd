#!/bin/sh
# Print the PCH IPs that are not power gated, from the PPFEAR registers of the
# PMC (a set bit means that the IP is power gated).  Names from Linux cnp.c
# and tgl.c.
names='PMC OPI-DMI SPI/eSPI XHCI SPA SPB SPC GBE SATA HDA_PGD0 HDA_PGD1 HDA_PGD2 HDA_PGD3 SPD LPSS LPC SMB ISH P2SB NPK_VNN SDX SPE Fuse SBR8 CSME_FSC USB3_OTG EXI CSE CSME_KVM CSME_PMT CSME_CLINK CSME_PTIO CSME_USBR CSME_SUSRAM CSME_SMT1 CSME_SMT4 CSME_SMS2 CSME_SMS1 CSME_RTC CSME_PSF SBR0 SBR1 SBR2 SBR3 SBR4 SBR5 CSME_PECI PSF1 PSF2 PSF3 PSF4 CNVI UFS0 EMMC SPF SBR6 SBR7 NPK_AON HDA_PGD4 HDA_PGD5 HDA_PGD6 PSF6 PSF7 PSF8 PSF9 RES_66 RES_67 RES_68 RES_69 RES_70 TBTLSX RES_72'
w0=$(/usr/local/sbin/memread 0xfe001000 0xd90 | awk '{print $3}')
w1=$(/usr/local/sbin/memread 0xfe001000 0xd94 | awk '{print $3}')
w2=$(/usr/local/sbin/memread 0xfe001000 0xd98 | awk '{print $3}')
echo "PPFEAR $w0 $w1 $w2"
i=0
on=
for n in $names; do
	case $((i / 32)) in 0) w=$w0 ;; 1) w=$w1 ;; *) w=$w2 ;; esac
	if [ $(( (w >> (i % 32)) & 1 )) -eq 0 ]; then on="$on $n"; fi
	i=$((i + 1))
done
echo "on:$on"
