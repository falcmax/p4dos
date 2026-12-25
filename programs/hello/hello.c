/* HELLO.ELF - example P4-DOS program: arguments, stdio, files, colours, memory. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include "p4dos.h"

int main(int argc, char **argv)
{
	const p4dos_api_t *api = p4dos_api;
	uint8_t old = api->con_getattr();
	api->con_setattr(P4DOS_ATTR(P4DOS_YELLOW, P4DOS_BLUE));
	printf(" Hello from a P4-DOS program! ");
	api->con_setattr(old);
	printf("\n\n");

	for (int i = 0; i < argc; i++)
		printf("  argv[%d] = \"%s\"\n", i, argv[i]);

	char cwd[128];
	if (getcwd(cwd, sizeof(cwd)))
		printf("  current directory: %s\n", cwd);

	/* newlib stdio on a file */
	FILE *f = fopen("HELLO.TXT", "w");
	if (f) {
		fprintf(f, "Written by HELLO.ELF, pi = %.5f\n", 3.14159265);
		fclose(f);
		f = fopen("HELLO.TXT", "r");
		char line[80] = "";
		if (f && fgets(line, sizeof(line), f))
			printf("  file HELLO.TXT says: %s", line);
		if (f)
			fclose(f);
		remove("HELLO.TXT");
	} else {
		printf("  cannot create HELLO.TXT\n");
	}

	/* the heap (PSRAM) */
	char *big = malloc(4 * 1024 * 1024);
	printf("  malloc(4 MB): %s\n", big ? "OK" : "failed");
	if (big)
		memset(big, 0x55, 4 * 1024 * 1024);
	free(big);

	p4dos_mem_info_t mi = { .size = sizeof(mi) };
	api->mem_info(&mi);
	printf("  free memory: %lu KB PSRAM, %lu KB internal\n", (unsigned long)(mi.psram_free / 1024),
	       (unsigned long)(mi.internal_free / 1024));
	return argc - 1;
}
