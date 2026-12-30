/*
 * padtest gen AMP SECONDS: write a 1 kHz sine of amplitude AMP (0..1) as
 * 16-bit stereo 48 kHz little-endian samples to standard output.
 * padtest peak: read 16-bit little-endian samples from standard input and
 * print the peak and the RMS of the samples, ignoring digital silence.
 */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

int
main(int argc, char **argv)
{
	if (argc == 4 && strcmp(argv[1], "gen") == 0) {
		double amp = atof(argv[2]);
		int n = (int)(atof(argv[3]) * 48000), i;
		for (i = 0; i < n; i++) {
			short v = (short)lrint(amp * 32767.0 *
			    sin(2 * M_PI * 1000.0 * i / 48000.0));
			unsigned char b[4] = { v & 0xff, (v >> 8) & 0xff,
			    v & 0xff, (v >> 8) & 0xff };
			fwrite(b, 1, 4, stdout);
		}
		return 0;
	}
	if (argc == 2 && strcmp(argv[1], "peak") == 0) {
		unsigned char b[2];
		long n = 0, peak = 0;
		double sum = 0;
		while (fread(b, 1, 2, stdin) == 2) {
			short v = (short)(b[0] | (b[1] << 8));
			long a = v < 0 ? -(long)v : v;
			if (a < 8)
				continue;
			n++;
			sum += (double)v * v;
			if (a > peak)
				peak = a;
		}
		printf("samples=%ld peak=%ld rms=%.0f\n", n, peak,
		    n ? sqrt(sum / n) : 0.0);
		return 0;
	}
	fprintf(stderr, "usage: padtest gen AMP SECONDS | padtest peak\n");
	return 2;
}
