/*
 * P4-DOS program startup. The loader has already copied and relocated the image and
 * zeroed .bss; this keeps the API pointer, runs the constructors, then main().
 */
#include <stdio.h>
#include <stdlib.h>
#include "p4dos.h"

const p4dos_api_t *p4dos_api;
void *__dso_handle = 0;

/* default note: 32 KB stack. P4DOS_PROGRAM() in a program puts its own note first. */
__attribute__((section(".note.p4dos.default"), used, aligned(4)))
static const struct { uint32_t namesz, descsz, type; char name[8]; p4dos_prog_note_t desc; }
p4dos_default_note = { 6, sizeof(p4dos_prog_note_t), P4DOS_NOTE_TYPE, P4DOS_NOTE_NAME,
                       { P4DOS_PROG_MAGIC, P4DOS_API_VERSION, 0, 0 } };

extern int main(int argc, char **argv);
extern void __libc_init_array(void);
extern void __libc_fini_array(void);

__attribute__((weak)) void _init(void) {}
__attribute__((weak)) void _fini(void) {}

__attribute__((section(".text.start"), used))
int _start(const p4dos_api_t *api, int argc, char **argv)
{
	p4dos_api = api;
	if (api->magic != P4DOS_API_MAGIC)
		return 255;
	/* stdout unbuffered: text reaches the console before a following con_setattr() or
	 * con_gotoxy() (newlib still makes one write per printf) */
	setvbuf(stdout, NULL, _IONBF, 0);
	atexit(__libc_fini_array);   /* destructors and .fini_array at exit() */
	__libc_init_array();
	exit(main(argc, argv));
}
