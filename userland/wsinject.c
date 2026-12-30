#include <sys/ioctl.h>
#include <sys/time.h>
#include <dev/wscons/wsconsio.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <time.h>
int main(int argc, char **argv)
{
    int fd = open("/dev/wsmouse", O_WRONLY);
    if (fd < 0) { perror("open /dev/wsmouse"); return 1; }
    struct wscons_event ev;
    memset(&ev, 0, sizeof ev);
    ev.type = WSCONS_EVENT_MOUSE_DELTA_X; ev.value = atoi(argv[1]);
    clock_gettime(CLOCK_MONOTONIC, &ev.time);
    if (ioctl(fd, WSMUXIO_INJECTEVENT, &ev) < 0) perror("inject dx");
    ev.type = WSCONS_EVENT_MOUSE_DELTA_Y; ev.value = atoi(argv[2]);
    if (ioctl(fd, WSMUXIO_INJECTEVENT, &ev) < 0) perror("inject dy");
    return 0;
}
