/* MTEST: shows the mouse events until Esc */
#include <stdio.h>
#include "p4dos.h"

int main(void)
{
	p4dos_mouse_t m = { .size = sizeof(m) };
	printf("mouse present: %d at %ld,%ld cell %ld,%ld - Esc ends\n", p4dos_api->mouse_get(&m),
	       (long)m.x, (long)m.y, (long)m.col, (long)m.row);
	p4dos_api->mouse_mode(P4DOS_MOUSE_BUTTONS | P4DOS_MOUSE_MOVE | P4DOS_MOUSE_CURSOR);
	for (;;) {
		int k = p4dos_api->con_getkey();
		if (k == P4DOS_KEY_ESC)
			break;
		if (k != P4DOS_KEY_MOUSE) {
			printf("key %03x\n", k);
			continue;
		}
		p4dos_api->mouse_event(&m);
		static const char *t[] = { "?", "down", "up", "move", "wheel" };
		printf("%-5s x=%4ld y=%3ld cell %3ld,%2ld buttons %lu button %lu wheel %ld clicks %lu mods %lu\n",
		       t[m.type < 5 ? m.type : 0], (long)m.x, (long)m.y, (long)m.col, (long)m.row,
		       (unsigned long)m.buttons, (unsigned long)m.button, (long)m.wheel, (unsigned long)m.clicks,
		       (unsigned long)m.mods);
	}
	return 0;
}
