/* After make: cc -I. -o sbctest sbctest.c sbc_encode.c */
#include <sys/types.h>
#include <sys/socket.h>
#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <unistd.h>

#include "sbc_encode.h"

int
main(void)
{
	int aud[2], media[2];
	int16_t pcm[5 * 4 * 4 * 2] = { 0 };
	uint8_t packet[128];
	int i;

	assert(pipe(aud) == 0);
	assert(socketpair(AF_LOCAL, SOCK_DGRAM, 0, media) == 0);
	assert(write(aud[1], pcm, sizeof(pcm)) == sizeof(pcm));
	close(aud[1]);

	/* Four blocks, four subbands, joint stereo: 204 bits per frame.
	 * MTU 117 fits four frames. The last packet has just one. */
	for (i = 0; i < 2; i++) {
		int frames = i == 0 ? 4 : 1;
		int size = 13 + frames * 26;

		assert(stream(aud[0], media[0], MODE_JOINT, FREQ_48K,
		    BANDS_4, BLOCKS_4, ALLOC_LOUDNESS, 34, 117, 0) == size);
		assert(read(media[1], packet, sizeof(packet)) == size);
		assert(packet[12] == frames);
		assert(packet[7] == i * 64);
		assert(packet[size - 1] % 16 == 0);
	}
	return 0;
}
