#!/bin/sh
export PATH=/sbin:/usr/sbin:/bin:/usr/bin:/usr/pkg/bin:/usr/local/bin
export LIBVA_DRIVERS_PATH=/usr/local/lib/dri LIBVA_DRIVER_NAME=iHD
job() { ffmpeg8 -hide_banner -loglevel error -vaapi_device /dev/dri/renderD128 -f lavfi -i testsrc=duration=$1:size=1920x1080:rate=60 -vf format=nv12,hwupload -c:v h264_vaapi -f null - 2>&1 | tail -3; }
echo "baseline: $(job 2; echo rc $?)"
sysctl -w hw.i915tlbfail=3
job 25 & bg=$!
sleep 2
for i in 1 2 3 4 5 6 7 8; do job 1; echo "short $i rc $? tlbfail left $(sysctl -n hw.i915tlbfail)"; sync; done
wait $bg; echo "long job done rc $?"
dmesg | grep -iE 'TLB|wedge|reset|unconfirmed|hang|EIO' | tail -8 | sed 's/^\[ *\([0-9]*\)\.[0-9]*\] /\1 /' | cut -c1-160
echo "after: $(job 2; echo rc $?)"
echo DONE
