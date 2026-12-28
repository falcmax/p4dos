/* P4-5 POLYSYNTH - a 5-voice analog-style polysynth for P4-DOS (API 10).
 *
 * The architecture of the classic late-70s American polysynths: per voice two oscillators
 * (A: saw/pulse, hard sync to B; B: saw/triangle/pulse, can run as a low-frequency
 * oscillator), noise, a resonant 4-pole low-pass filter and two ADSR envelopes; poly-mod
 * (the filter envelope and oscillator B modulating A's pitch and width and the filter at
 * audio rate), a global LFO mixed with noise on the modulation wheel, glide and unison.
 *
 *   synth.h    parameters, voices, the engine's interface
 *   engine.c   the sound: oscillators, filter, envelopes, voice allocation
 *   patch.c    the parameter table, the factory programs, the bank file
 *   ui.c       the panel in text mode (160x45), keyboard and mouse
 *   main.c     the main loop: MIDI, audio stream, PC keyboard as a piano
 */
#ifndef SYNTH_H
#define SYNTH_H

#include <stdint.h>
#include "p4dos.h"

#define A (p4dos_api)

#define RATE        44100
#define MAX_VOICES  8
#define BLOCK       32          /* frames between control-rate updates (0.7 ms) */
#define NPROG       40

/* ---- parameters (the values a program stores) ---- */
enum {
	/* poly-mod */
	P_PM_FENV, P_PM_OSCB, P_PM_FREQA, P_PM_PWA, P_PM_FILT,
	/* LFO */
	P_LFO_RATE, P_LFO_SHAPE, P_LFO_AMT,
	/* wheel-mod */
	P_WM_MIX, P_WM_FREQA, P_WM_FREQB, P_WM_PWA, P_WM_PWB, P_WM_FILT,
	/* oscillator A */
	P_A_FREQ, P_A_SAW, P_A_PULSE, P_A_PW, P_A_SYNC,
	/* oscillator B */
	P_B_FREQ, P_B_FINE, P_B_SAW, P_B_TRI, P_B_PULSE, P_B_PW, P_B_LO, P_B_KBD,
	/* mixer */
	P_MIX_A, P_MIX_B, P_MIX_N,
	/* filter */
	P_F_CUT, P_F_RES, P_F_ENV, P_F_KBD,
	/* filter envelope */
	P_FE_A, P_FE_D, P_FE_S, P_FE_R,
	/* amplifier envelope */
	P_AE_A, P_AE_D, P_AE_S, P_AE_R,
	/* global */
	P_GLIDE, P_UNISON, P_VOICES, P_VEL_F, P_VEL_A, P_BEND, P_DRIFT, P_VOL,
	NPARAM
};

enum { T_KNOB, T_SWITCH, T_CHOICE };

typedef struct {
	const char *label;          /* on the panel (10 characters at most) */
	const char *help;           /* the status line */
	int8_t section;
	int8_t type;
	int16_t min, max, def;
	const char *const *choices; /* T_CHOICE */
} param_def_t;

enum { S_POLYMOD, S_LFO, S_WHEEL, S_OSCA, S_OSCB, S_MIXER, S_FILTER, S_FENV, S_AENV, S_GLOBAL, NSECTION };

typedef struct {
	char name[16];
	int16_t v[NPARAM];
} program_t;

extern const param_def_t g_param[NPARAM];
extern const char *const g_section_name[NSECTION];
extern program_t g_bank[NPROG];
extern program_t g_cur;         /* the program being played and edited */
extern int g_prog;              /* its slot, 0-39 */
extern int g_edited;            /* changed since it was loaded or saved */

/* ---- performance state (not stored) ---- */
typedef struct {
	float wheel;                /* 0..1 */
	float bend;                 /* -1..1 */
	int sustain;
	float expr;                 /* CC 7: 0..1 */
} perf_t;
extern perf_t g_perf;

/* engine.c */
void engine_init(void);
void engine_params_changed(void);      /* after a change to g_cur */
void engine_async(int on);             /* 1: render in the audio callback, calls queued */
void engine_note_on(int note, int vel);
void engine_note_off(int note);
void engine_all_off(int hard);
void engine_sustain(int on);
void engine_render(int16_t *out, int frames);
int engine_voices_busy(void);
uint8_t *engine_held_notes(void);      /* 128 flags: keys held (for the panel) */
float engine_peak(void);               /* output peak since the last call, 0..1+ */

/* patch.c */
void patch_init_program(program_t *p, const char *name);
void patch_factory(void);
int patch_load_bank(const char *path);   /* 0 ok */
int patch_save_bank(const char *path);
void patch_select(int slot);             /* load g_bank[slot] into g_cur */
void patch_store(void);                  /* g_cur into its slot (and the file) */
const char *patch_value_text(int id, int v, char *buf, int n);

/* ui.c */
void ui_init(void);
void ui_done(void);
void ui_draw_all(void);
void ui_draw_param(int id);
void ui_draw_title(void);
void ui_draw_keys(void);
void ui_draw_status(const char *msg);
void ui_meter(int cpu, unsigned long gaps, float peak, int busy);
/* a key from con_getkey: returns 1 to quit */
int ui_key(int k);
int ui_play_mode(void);                  /* the PC keyboard plays notes */
void ui_set_midi_name(const char *name);
void ui_set_from_midi(int id, int cc_value);
void ui_program_changed(void);          /* g_cur replaced: draw everything again */   /* a MIDI control change moves a parameter */

/* main.c */
extern char g_bank_path[200];
void main_flush_audio(void);             /* keep the stream fed during slow UI work */

#endif
