/* CRASH.ELF - tests the program protection of P4-DOS: each option crashes or hangs on purpose,
 * the BIOS must stop the program and go back to the prompt. */
#include <stdio.h>
#include <string.h>
#include <strings.h>
#include <stdint.h>
#include "p4dos.h"

static volatile int sink;

static int recurse(int n)
{
	volatile char buf[256];
	buf[0] = (char)n;
	return recurse(n + 1) + buf[0];
}

int main(int argc, char **argv)
{
	const char *t = argc > 1 ? argv[1] : "";
	if (!strcasecmp(t, "NULL")) {
		printf("Writing to a NULL pointer...\n");
		*(volatile int *)0 = 1;
	} else if (!strcasecmp(t, "READ")) {
		printf("Reading address 0x10...\n");
		sink = *(volatile int *)0x10;
	} else if (!strcasecmp(t, "ILL")) {
		printf("Running an illegal instruction...\n");
		__asm__ volatile(".word 0x00000000");
	} else if (!strcasecmp(t, "JUMP")) {
		printf("Jumping to address 0x12345678...\n");
		void (*f)(void) = (void (*)(void))0x12345678;
		f();
	} else if (!strcasecmp(t, "STACK")) {
		printf("Endless recursion...\n");
		sink = recurse(0);
	} else if (!strcasecmp(t, "CON")) {
		/* the console's lock is held when the bad pointer is read */
		printf("Passing a bad pointer to con_write...\n");
		p4dos_api->con_write((const char *)0x10, 16);
	} else if (!strcasecmp(t, "FILE")) {
		/* the file system's lock is held when the data is copied to the bad buffer */
		const char *path = argc > 2 ? argv[2] : "C:\\P4DOS\\KERNEL.ELF";
		const int fd = p4dos_api->f_open(path, P4DOS_O_RDONLY);
		if (fd < 0) {
			printf("Cannot open %s\n", path);
			return 1;
		}
		printf("Reading %s into a bad buffer...\n", path);
		p4dos_api->f_read(fd, (void *)0x10, 4096);
	} else if (!strcasecmp(t, "LOOP")) {
		printf("Endless loop: press Ctrl+Break (or Ctrl+C three times) to stop it\n");
		for (;;)
			sink++;
	} else {
		printf("CRASH NULL|READ|ILL|JUMP|STACK|CON|FILE|LOOP - crashes on purpose\n"
		       "  CON, FILE: a bad pointer passed to the BIOS (con_write, f_read [file])\n");
		return 1;
	}
	printf("Still alive?\n");
	return 0;
}
