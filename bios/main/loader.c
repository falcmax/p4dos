/*
 * Program loader and processes.
 *
 * A P4-DOS program is an ELF32 RISC-V executable linked at address 0 with its relocations
 * kept (-Wl,--emit-relocs), carrying a .note.p4dos section. The loader copies its PT_LOAD
 * segments into PSRAM at any address, re-applies the absolute relocations for that address
 * (R_RISCV_32, HI20, LO12_I, LO12_S; PC-relative ones need nothing), writes the image back
 * to memory and drops stale cache lines, then runs the entry point in a new task with the
 * stack the note asks for. The caller blocks until the program exits (DOS model: one
 * program in the foreground, nested execs allowed). Memory, files and directories the
 * program leaves behind are freed when it exits.
 *
 * Protection: an exception (bad pointer, illegal instruction, stack overflow watchpoint) in
 * the program's own code ends the program with a message instead of a panic: the exception
 * handler is wrapped (-Wl,--wrap=xt_unhandled_exception) and, when the faulting PC is in
 * the image of the program running on that core, the saved PC is turned to proc_fault_tramp,
 * which moves to the top of the program's stack and exits. Ctrl+Break (or Ctrl+C three times
 * in a second) stops a program the same way: its task is suspended and, when its saved PC is
 * in its own code (never inside a BIOS call, which may hold a lock), redirected.
 * A fault inside a BIOS call made by the program (a bad pointer passed to the API) ends the
 * program the same way when it is safe to leave the BIOS code half done: in the program's task,
 * not in an interrupt, with interrupts enabled (no critical section or spinlock held) and the
 * scheduler running. The mutexes the task holds are given back first: every take and give of a
 * mutex by a program's task is tracked (-Wl,--wrap of the queue functions).
 * Not covered: stray writes to valid BIOS memory (no user mode/PMP isolation yet).
 */
#include <stdio.h>
#include <string.h>
#include <strings.h>
#include <ctype.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/semphr.h"
#include "esp_log.h"
#include "esp_heap_caps.h"
#include "esp_cache.h"
#include "riscv/rvruntime-frames.h"
#include "soc/soc.h"
#include "esp_attr.h"
#include "hal/assist_debug_hal.h"
#include "bios.h"

static const char *TAG = "loader";

#define TLS_INDEX       2
#define MAX_HELD        8
#define DEFAULT_STACK   (32 * 1024)
#define MAX_STACK       (4 * 1024 * 1024)
#define LOAD_ALIGN      4096
#define STACK_PAD       1024   /* below the stack: an overflow writes a little before the guard stops it */
#define MAX_ARGS        64
#define MAX_ENV         64

/* ---- ELF32 ---- */
typedef struct {
	uint8_t e_ident[16];
	uint16_t e_type, e_machine;
	uint32_t e_version, e_entry, e_phoff, e_shoff, e_flags;
	uint16_t e_ehsize, e_phentsize, e_phnum, e_shentsize, e_shnum, e_shstrndx;
} elf_ehdr_t;

typedef struct {
	uint32_t p_type, p_offset, p_vaddr, p_paddr, p_filesz, p_memsz, p_flags, p_align;
} elf_phdr_t;

typedef struct {
	uint32_t sh_name, sh_type, sh_flags, sh_addr, sh_offset, sh_size, sh_link, sh_info, sh_addralign, sh_entsize;
} elf_shdr_t;

typedef struct {
	uint32_t st_name, st_value, st_size;
	uint8_t st_info, st_other;
	uint16_t st_shndx;
} elf_sym_t;

typedef struct {
	uint32_t r_offset, r_info;
	int32_t r_addend;
} elf_rela_t;

#define ET_EXEC      2
#define EM_RISCV     243
#define PT_LOAD      1
#define SHT_SYMTAB   2
#define SHT_RELA     4
#define SHF_ALLOC    2
#define SHN_UNDEF    0
#define SHN_ABS      0xFFF1

#define R_RISCV_NONE        0
#define R_RISCV_32          1
#define R_RISCV_BRANCH      16
#define R_RISCV_JAL         17
#define R_RISCV_CALL        18
#define R_RISCV_CALL_PLT    19
#define R_RISCV_PCREL_HI20  23
#define R_RISCV_PCREL_LO12_I 24
#define R_RISCV_PCREL_LO12_S 25
#define R_RISCV_HI20        26
#define R_RISCV_LO12_I      27
#define R_RISCV_LO12_S      28
#define R_RISCV_ADD8        33
#define R_RISCV_SUB64       40
#define R_RISCV_ALIGN       43
#define R_RISCV_RVC_BRANCH  44
#define R_RISCV_RVC_JUMP    45
#define R_RISCV_RELAX       51
#define R_RISCV_SUB6        52
#define R_RISCV_SET32       56
#define R_RISCV_32_PCREL    57

/* ---- processes ---- */

typedef struct alloc_hdr {
	struct alloc_hdr *next, *prev;
	uint32_t size;
	uint32_t magic;
} alloc_hdr_t;
#define ALLOC_MAGIC 0xA110C8EDu

struct proc {
	proc_t *parent;
	uint8_t *image;
	uint32_t image_size;
	p4dos_entry_t entry;
	int argc;
	char **argv;
	char *argblock;
	uint8_t *stack;
	StaticTask_t *tcb;
	TaskHandle_t task;
	SemaphoreHandle_t done;
	int exit_code;
	uint32_t stack_size;
	volatile uint8_t faulted;   /* 1 exception, 2 stopped by Ctrl+Break */
	volatile bool break_req;    /* Ctrl+Break asked: waits inside the BIOS give up */
	uint32_t fault_cause, fault_pc, fault_tval, fault_ra;
	alloc_hdr_t allocs;   /* list head */
	char name[16];
	int8_t std[3];        /* standard handles: a file fd, P4DOS_STD_CON or P4DOS_STD_NUL */
	/* the audio task (snd_audio_start, API 11): the program's callback, on core 1 above it */
	TaskHandle_t audio_task;
	StaticTask_t *audio_tcb;
	uint8_t *audio_stack;
	void (*audio_fn)(void *);
	void *audio_arg;
	volatile bool audio_done;     /* audio_fn returned */
	volatile bool kill_fault;     /* the audio task crashed: the program ends as crashed */
	/* mutexes the program's task holds (taken inside BIOS calls), given back if it faults there */
	SemaphoreHandle_t held[MAX_HELD];
	bool held_rec[MAX_HELD];      /* recursive mutex */
	uint8_t nheld;
	bool held_overflow;           /* more than MAX_HELD: a fault inside the BIOS is not recovered */
	bool fault_in_bios;           /* the fault was inside a BIOS call */
	uint32_t fault_caller;        /* a return address into the program found on its stack (0 = none):
	                               * that call, or one just before it (no frame pointers) */
};

#define AUDIO_STACK  16384        /* internal RAM: faster than PSRAM for the callback's locals */
#define AUDIO_PRIO   6

static SemaphoreHandle_t s_mem_lock;
static TaskHandle_t s_break_task;
static void break_task(void *arg);
static char *s_env[MAX_ENV];

void loader_init(void)
{
	s_mem_lock = xSemaphoreCreateMutex();
	xTaskCreatePinnedToCore(break_task, "break", 3072, NULL, 10, &s_break_task, 0);
	env_set("COMSPEC", "C:\\P4DOS\\KERNEL.ELF");
	env_set("PATH", "C:\\P4DOS\\BIN;D:\\P4DOS\\BIN");
	env_set("PROMPT", "$P$G");
}

proc_t *proc_current(void)
{
	return (proc_t *)pvTaskGetThreadLocalStoragePointer(NULL, TLS_INDEX);
}

int proc_std(int i)
{
	proc_t *p = proc_current();
	return p && i >= 0 && i < 3 ? p->std[i] : P4DOS_STD_CON;
}

int proc_set_std(int i, int fd)
{
	proc_t *p = proc_current();
	if (!p || i < 0 || i > 2)
		return -P4DOS_EINVAL;
	const int old = p->std[i];
	p->std[i] = fd;
	return old;
}

/* ---------------- memory owned by programs ---------------- */

void *proc_alloc(uint32_t size)
{
	proc_t *p = proc_current();
	alloc_hdr_t *h = heap_caps_aligned_alloc(16, sizeof(alloc_hdr_t) + size, MALLOC_CAP_SPIRAM);
	if (!h)
		return NULL;
	h->size = size;
	h->magic = ALLOC_MAGIC;
	h->prev = h->next = NULL;
	if (p) {
		xSemaphoreTake(s_mem_lock, portMAX_DELAY);
		h->next = p->allocs.next;
		h->prev = &p->allocs;
		if (h->next)
			h->next->prev = h;
		p->allocs.next = h;
		xSemaphoreGive(s_mem_lock);
	}
	return h + 1;
}

void proc_free(void *ptr)
{
	if (!ptr)
		return;
	alloc_hdr_t *h = ((alloc_hdr_t *)ptr) - 1;
	if (h->magic != ALLOC_MAGIC) {
		ESP_LOGE(TAG, "free of a bad pointer %p", ptr);
		return;
	}
	h->magic = 0;
	xSemaphoreTake(s_mem_lock, portMAX_DELAY);
	if (h->prev)
		h->prev->next = h->next;
	if (h->next)
		h->next->prev = h->prev;
	xSemaphoreGive(s_mem_lock);
	heap_caps_free(h);
}

void *proc_realloc(void *ptr, uint32_t size)
{
	if (!ptr)
		return proc_alloc(size);
	if (size == 0) {
		proc_free(ptr);
		return NULL;
	}
	alloc_hdr_t *h = ((alloc_hdr_t *)ptr) - 1;
	if (h->magic != ALLOC_MAGIC)
		return NULL;
	if (size <= h->size)
		return ptr;
	void *n = proc_alloc(size);
	if (!n)
		return NULL;
	memcpy(n, ptr, h->size);
	proc_free(ptr);
	return n;
}

static void free_all(proc_t *p)
{
	int n = 0;
	alloc_hdr_t *h = p->allocs.next;
	while (h) {
		alloc_hdr_t *next = h->next;
		h->magic = 0;
		heap_caps_free(h);
		h = next;
		n++;
	}
	p->allocs.next = NULL;
	if (n)
		ESP_LOGD(TAG, "%s: freed %d blocks left allocated", p->name, n);
}

/* ---------------- environment ---------------- */

const char *env_get(const char *name)
{
	const size_t n = strlen(name);
	for (int i = 0; i < MAX_ENV; i++)
		if (s_env[i] && !strncasecmp(s_env[i], name, n) && s_env[i][n] == '=')
			return s_env[i] + n + 1;
	return NULL;
}

int env_set(const char *name, const char *value)
{
	const size_t n = strlen(name);
	if (!n || strchr(name, '='))
		return -P4DOS_EINVAL;
	int free_slot = -1;
	for (int i = 0; i < MAX_ENV; i++) {
		if (s_env[i] && !strncasecmp(s_env[i], name, n) && s_env[i][n] == '=') {
			heap_caps_free(s_env[i]);
			s_env[i] = NULL;
		}
		if (!s_env[i] && free_slot < 0)
			free_slot = i;
	}
	if (!value || !*value)
		return 0;
	if (free_slot < 0)
		return -P4DOS_ENOMEM;
	char *e = heap_caps_malloc(n + strlen(value) + 2, MALLOC_CAP_SPIRAM);
	if (!e)
		return -P4DOS_ENOMEM;
	for (size_t i = 0; i < n; i++)
		e[i] = (char)toupper((unsigned char)name[i]);
	e[n] = '=';
	strcpy(e + n + 1, value);
	s_env[free_slot] = e;
	return 0;
}

int env_list(int index, char *buf, uint32_t max)
{
	int k = 0;
	for (int i = 0; i < MAX_ENV; i++) {
		if (!s_env[i])
			continue;
		if (k++ == index) {
			strncpy(buf, s_env[i], max - 1);
			buf[max - 1] = 0;
			return 1;
		}
	}
	return 0;
}

/* ---------------- ELF loading ---------------- */

static int load_elf(const uint8_t *f, uint32_t fsize, proc_t *p, p4dos_prog_note_t *note)
{
	const elf_ehdr_t *eh = (const elf_ehdr_t *)f;
	if (fsize < sizeof(*eh) || memcmp(eh->e_ident, "\x7f" "ELF", 4) || eh->e_ident[4] != 1 ||
	    eh->e_machine != EM_RISCV || eh->e_type != ET_EXEC)
		return -P4DOS_ENOEXEC;
	if (eh->e_phoff + (uint32_t)eh->e_phnum * sizeof(elf_phdr_t) > fsize ||
	    eh->e_shoff + (uint32_t)eh->e_shnum * sizeof(elf_shdr_t) > fsize || eh->e_shnum == 0)
		return -P4DOS_ENOEXEC;
	const elf_phdr_t *ph = (const elf_phdr_t *)(f + eh->e_phoff);
	const elf_shdr_t *sh = (const elf_shdr_t *)(f + eh->e_shoff);
	if (eh->e_shstrndx >= eh->e_shnum)
		return -P4DOS_ENOEXEC;
	const char *shstr = (const char *)f + sh[eh->e_shstrndx].sh_offset;

	/* the note */
	bool found = false;
	for (int i = 0; i < eh->e_shnum; i++) {
		if (strcmp(shstr + sh[i].sh_name, ".note.p4dos") != 0)
			continue;
		const uint8_t *n = f + sh[i].sh_offset;
		const uint32_t namesz = ((const uint32_t *)n)[0], descsz = ((const uint32_t *)n)[1],
		               type = ((const uint32_t *)n)[2];
		if (sh[i].sh_size >= 12 + 8 + sizeof(*note) && namesz == 6 && type == P4DOS_NOTE_TYPE &&
		    descsz >= sizeof(*note) && !memcmp(n + 12, P4DOS_NOTE_NAME, 6)) {
			memcpy(note, n + 12 + 8, sizeof(*note));
			found = note->magic == P4DOS_PROG_MAGIC;
		}
		break;
	}
	if (!found)
		return -P4DOS_ENOEXEC;
	if (note->api_version > P4DOS_API_VERSION) {
		con_printf("Program needs API version %u (this BIOS has %u)\n", (unsigned)note->api_version,
		           (unsigned)P4DOS_API_VERSION);
		return -P4DOS_ENOEXEC;
	}

	/* image size */
	uint32_t top = 0;
	for (int i = 0; i < eh->e_phnum; i++) {
		if (ph[i].p_type != PT_LOAD)
			continue;
		if (ph[i].p_offset + ph[i].p_filesz > fsize || ph[i].p_filesz > ph[i].p_memsz)
			return -P4DOS_ENOEXEC;
		if (ph[i].p_vaddr + ph[i].p_memsz > top)
			top = ph[i].p_vaddr + ph[i].p_memsz;
	}
	if (top == 0 || top > 64 * 1024 * 1024 || eh->e_entry >= top)
		return -P4DOS_ENOEXEC;
	const uint32_t size = (top + LOAD_ALIGN - 1) & ~(LOAD_ALIGN - 1);
	uint8_t *img = heap_caps_aligned_alloc(LOAD_ALIGN, size, MALLOC_CAP_SPIRAM);
	if (!img)
		return -P4DOS_ENOMEM;
	memset(img, 0, size);
	for (int i = 0; i < eh->e_phnum; i++)
		if (ph[i].p_type == PT_LOAD)
			memcpy(img + ph[i].p_vaddr, f + ph[i].p_offset, ph[i].p_filesz);

	/* relocations */
	const uint32_t base = (uint32_t)img;
	int nrel = 0;
	for (int i = 0; i < eh->e_shnum; i++) {
		if (sh[i].sh_type != SHT_RELA || sh[i].sh_info >= eh->e_shnum)
			continue;
		if (!(sh[sh[i].sh_info].sh_flags & SHF_ALLOC))
			continue;
		const uint32_t symsec = sh[i].sh_link;
		if (symsec >= eh->e_shnum || sh[symsec].sh_type != SHT_SYMTAB)
			goto bad;
		const elf_sym_t *syms = (const elf_sym_t *)(f + sh[symsec].sh_offset);
		const uint32_t nsyms = sh[symsec].sh_size / sizeof(elf_sym_t);
		const elf_rela_t *rel = (const elf_rela_t *)(f + sh[i].sh_offset);
		const uint32_t n = sh[i].sh_size / sizeof(elf_rela_t);
		if (sh[i].sh_offset + sh[i].sh_size > fsize || sh[symsec].sh_offset + sh[symsec].sh_size > fsize)
			goto bad;
		for (uint32_t r = 0; r < n; r++) {
			const uint32_t type = rel[r].r_info & 0xFF, si = rel[r].r_info >> 8;
			if (type == R_RISCV_NONE || type == R_RISCV_RELAX || type == R_RISCV_ALIGN)
				continue;
			const uint32_t off = rel[r].r_offset;
			if (off + 4 > top || si >= nsyms)
				goto bad;
			uint8_t *loc = img + off;
			const elf_sym_t *s = &syms[si];
			const bool abs = s->st_shndx == SHN_ABS || s->st_shndx == SHN_UNDEF;
			const uint32_t v = s->st_value + rel[r].r_addend + (abs ? 0 : base);
			uint32_t insn;
			memcpy(&insn, loc, 4);
			switch (type) {
			case R_RISCV_32:
				memcpy(loc, &v, 4);
				break;
			case R_RISCV_HI20:
				insn = (insn & 0xFFF) | ((v + 0x800) & 0xFFFFF000);
				memcpy(loc, &insn, 4);
				break;
			case R_RISCV_LO12_I:
				insn = (insn & 0x000FFFFF) | ((v & 0xFFF) << 20);
				memcpy(loc, &insn, 4);
				break;
			case R_RISCV_LO12_S:
				insn = (insn & 0x01FFF07F) | (((v >> 5) & 0x7F) << 25) | ((v & 0x1F) << 7);
				memcpy(loc, &insn, 4);
				break;
			case R_RISCV_BRANCH: case R_RISCV_JAL: case R_RISCV_CALL: case R_RISCV_CALL_PLT:
			case R_RISCV_PCREL_HI20: case R_RISCV_PCREL_LO12_I: case R_RISCV_PCREL_LO12_S:
			case R_RISCV_RVC_BRANCH: case R_RISCV_RVC_JUMP: case R_RISCV_32_PCREL:
				break;   /* position independent */
			default:
				if ((type >= R_RISCV_ADD8 && type <= R_RISCV_SUB64) || (type >= R_RISCV_SUB6 && type <= R_RISCV_SET32) ||
				    type == 60 || type == 61)   /* SET_ULEB128, SUB_ULEB128 */
					break;   /* differences (eh_frame) */
				con_printf("Unsupported relocation type %u at %08x\n", (unsigned)type, (unsigned)off);
				goto bad;
			}
			nrel++;
		}
	}

	/* write back the D-cache and drop stale I-cache lines, in 64 KB pieces */
	for (uint32_t o = 0; o < size; o += 65536) {
		const uint32_t k = size - o > 65536 ? 65536 : size - o;
		esp_cache_msync(img + o, k, ESP_CACHE_MSYNC_FLAG_DIR_C2M | ESP_CACHE_MSYNC_FLAG_INVALIDATE);
	}
	p->image = img;
	p->image_size = size;
	p->entry = (p4dos_entry_t)(img + eh->e_entry);
	ESP_LOGI(TAG, "loaded at %p, %u bytes, %d relocations", img, (unsigned)size, nrel);
	return 0;
bad:
	heap_caps_free(img);
	return -P4DOS_ENOEXEC;
}

/* ---------------- running ---------------- */

/* ---------------- protection ---------------- */

static const char *cause_name(uint32_t c)
{
	switch (c) {
	case 0: return "Instruction address misaligned";
	case 1: return "Instruction access fault";
	case 2: return "Illegal instruction";
	case 3: return "Stack overflow";
	case 4: return "Load address misaligned";
	case 5: return "Load access fault";
	case 6: return "Store address misaligned";
	case 7: return "Store access fault";
	default: return "Exception";
	}
}

static inline bool in_image(const proc_t *p, uint32_t pc)
{
	return pc >= (uint32_t)p->image && pc < (uint32_t)p->image + p->image_size;
}

static void release_held(proc_t *p);

static void __attribute__((noreturn, used)) proc_fault_main(proc_t *p)
{
	release_held(p);   /* before the console: its lock may be one of them */
	con_setattr(P4DOS_ATTR(P4DOS_LIGHTGRAY, P4DOS_BLACK));
	if (p->faulted == 2) {
		con_flush_keys();   /* the Ctrl+C presses that asked for it */
		con_printf("\n^Break - %s stopped\n", p->name);
	} else if (p->fault_in_bios) {
		con_printf("\n%s crashed: %s in a BIOS call", p->name, cause_name(p->fault_cause));
		if (p->fault_caller)
			con_printf(" near %s+0x%lx", p->name, (unsigned long)(p->fault_caller - (uint32_t)p->image));
		if (p->fault_cause == 1 || (p->fault_cause >= 4 && p->fault_cause <= 7))
			con_printf(", address 0x%08lx", (unsigned long)p->fault_tval);
		con_printf(" (BIOS pc 0x%08lx)\n", (unsigned long)p->fault_pc);
	} else {
		if (in_image(p, p->fault_pc))
			con_printf("\n%s crashed: %s at %s+0x%lx", p->name, cause_name(p->fault_cause), p->name,
			           (unsigned long)(p->fault_pc - (uint32_t)p->image));
		else   /* jumped out of its code: where from */
			con_printf("\n%s crashed: %s, called from %s+0x%lx", p->name, cause_name(p->fault_cause),
			           p->name, (unsigned long)(p->fault_ra - (uint32_t)p->image));
		if (p->fault_cause == 1 || (p->fault_cause >= 4 && p->fault_cause <= 7))
			con_printf(", address 0x%08lx", (unsigned long)p->fault_tval);
		con_puts("\n");
	}
	proc_exit(p->faulted == 2 ? 254 : 255);
}

/* reached with a0 = proc, a1 = top of its stack: the faulting stack may be unusable */
static void __attribute__((naked, noreturn)) proc_fault_tramp(void)
{
	__asm__ volatile("mv sp, a1\n"
	                 "j proc_fault_main\n");
}

static inline uint32_t stack_top(const proc_t *p)
{
	/* below FreeRTOS's top of stack: the hardware stack guard faults at or above it */
	return (((uint32_t)p->stack + STACK_PAD + p->stack_size) & ~15u) - 256;
}

static void __attribute__((noreturn, used)) audio_fault_main(proc_t *p)
{
	/* the audio task stops here; the break task ends the program as crashed */
	p->kill_fault = true;
	if (s_break_task)
		xTaskNotifyGive(s_break_task);
	for (;;)
		vTaskSuspend(NULL);
}

static void __attribute__((naked, noreturn)) audio_fault_tramp(void)
{
	__asm__ volatile("mv sp, a1\n"
	                 "j audio_fault_main\n");
}

/* a fault in the audio task: noted in p, the task parked on its own stack */
static void IRAM_ATTR redirect_audio(proc_t *p, RvExcFrame *f, uint32_t cause)
{
	p->fault_cause = cause;
	p->fault_pc = f->mepc;
	p->fault_tval = f->mtval;
	p->fault_ra = f->ra;
	f->mepc = (uint32_t)audio_fault_tramp;
	f->a0 = (uint32_t)p;
	f->a1 = (((uint32_t)p->audio_stack + AUDIO_STACK) & ~15u) - 256;
}

static void IRAM_ATTR redirect(proc_t *p, RvExcFrame *f, uint8_t why)
{
	p->faulted = why;
	p->fault_cause = f->mcause & 0x1F;
	p->fault_pc = f->mepc;
	p->fault_tval = f->mtval;
	p->fault_ra = f->ra;
	f->mepc = (uint32_t)proc_fault_tramp;
	f->a0 = (uint32_t)p;
	f->a1 = stack_top(p);
}

/* v is a return address in the program: right after a call (jal/jalr ra, or c.jal/c.jalr) */
static bool IRAM_ATTR is_return_addr(const proc_t *p, uint32_t v)
{
	if ((v & 1) || !in_image(p, v) || v < (uint32_t)p->image + 4)
		return false;
	const uint16_t *h = (const uint16_t *)v;
	const uint32_t ins = h[-2] | (uint32_t)h[-1] << 16;
	if (((ins & 0x7f) == 0x67 || (ins & 0x7f) == 0x6f) && ((ins >> 7) & 0x1f) == 1)
		return true;
	const uint16_t c = h[-1];
	return ((c & 0xf07f) == 0x9002 && (c & 0x0f80)) || (c & 0xe003) == 0x2001;
}

/* The program's return address of the BIOS call that faulted: ra if the BIOS function had not
 * saved it yet, else the first return address into the program found going up its stack. */
static uint32_t IRAM_ATTR find_caller(const proc_t *p, const RvExcFrame *f)
{
	if (is_return_addr(p, f->ra))
		return f->ra;
	const uint32_t lo = (uint32_t)p->stack + STACK_PAD, hi = lo + p->stack_size;
	uint32_t sp = f->sp & ~3u;
	if (sp < lo || sp >= hi)
		return 0;
	for (int n = 0; n < 2048 && sp < hi; n++, sp += 4) {
		const uint32_t v = *(const uint32_t *)sp;
		if (is_return_addr(p, v))
			return v;
	}
	return 0;
}

/* a fault in BIOS code running in the program's task: safe to end the program there? */
static bool IRAM_ATTR bios_call_recoverable(const proc_t *p, const RvExcFrame *f)
{
	return !xPortInIsrContext() && (f->mstatus & (1u << 7)) /* MPIE: interrupts were enabled */ &&
	       xTaskGetSchedulerState() == taskSCHEDULER_RUNNING && !p->held_overflow;
}

void __real_xt_unhandled_exception(void *frame);

void IRAM_ATTR __wrap_xt_unhandled_exception(void *frame)
{
	RvExcFrame *f = frame;
	proc_t *p = (proc_t *)pvTaskGetThreadLocalStoragePointer(NULL, TLS_INDEX);
	/* a jump to a bad address faults with the PC there: then the return address tells */
	const uint32_t cause = f->mcause & 0x1F;
	if (p && !p->faulted && p->task == xTaskGetCurrentTaskHandle() &&
	    (in_image(p, f->mepc) || (cause <= 2 && in_image(p, f->ra)))) {
		redirect(p, f, 1);
		return;   /* the vector restores the frame: execution goes on in proc_fault_tramp */
	}
	if (p && !p->faulted && !p->kill_fault && p->audio_task && p->audio_task == xTaskGetCurrentTaskHandle() &&
	    (in_image(p, f->mepc) || (cause <= 2 && in_image(p, f->ra)))) {
		redirect_audio(p, f, cause);
		return;
	}
	if (p && !p->faulted && p->task == xTaskGetCurrentTaskHandle() && bios_call_recoverable(p, f)) {
		p->fault_in_bios = true;
		p->fault_caller = find_caller(p, f);
		redirect(p, f, 1);
		return;
	}
	__real_xt_unhandled_exception(frame);
}

/* The hardware stack guard (SP below the task's stack) comes as an interrupt, through
 * panicHandler: a program's stack overflow ends the program too. The latched interrupt is
 * cleared and the monitor stopped until the next task switch (SP is still out of bounds until
 * proc_fault_tramp moves it). */
void __real_panicHandler(void *frame);

void IRAM_ATTR __wrap_panicHandler(void *frame)
{
	RvExcFrame *f = frame;
	const uint32_t core = xPortGetCoreID();
	proc_t *p = (proc_t *)pvTaskGetThreadLocalStoragePointer(NULL, TLS_INDEX);
	/* the assist-debug interrupt reaches both cores: the one whose guard did not fire leaves
	 * it to the other (which handles a program's overflow, or panics for a BIOS task). The
	 * other core may already have handled and cleared it by the time this one looks: then
	 * neither guard shows as fired, and there is nothing left to do either. */
	if (f->mcause == ETS_ASSIST_DEBUG_INUM && !assist_debug_hal_is_sp_ovf_fired(core))
		return;
	/* p comes from the TLS of the task this core runs (the task handle query does not answer
	 * the same inside this interrupt) */
	if (f->mcause == ETS_ASSIST_DEBUG_INUM && assist_debug_hal_is_sp_ovf_fired(core) && p && !p->faulted &&
	    (in_image(p, f->mepc) || in_image(p, f->ra))) {
		assist_debug_hal_sp_mon_disable(core);
		assist_debug_hal_sp_int_clear(core);
		/* the audio task's stack is in internal RAM, the program's in PSRAM */
		const uint32_t sp = f->sp;
		if (p->audio_stack && !p->kill_fault && sp < (uint32_t)p->audio_stack + AUDIO_STACK &&
		    sp + 65536 > (uint32_t)p->audio_stack) {
			redirect_audio(p, f, 3);
			return;
		}
		redirect(p, f, 1);
		p->fault_cause = 3;   /* reported as a stack overflow */
		return;
	}
	__real_panicHandler(frame);
}

/* ---------------- mutexes held by a program's task ---------------- */

/* the process whose main task is running (not its audio task, not a BIOS task) */
static inline IRAM_ATTR proc_t *task_proc(void)
{
	if (xTaskGetSchedulerState() == taskSCHEDULER_NOT_STARTED)
		return NULL;
	proc_t *p = (proc_t *)pvTaskGetThreadLocalStoragePointer(NULL, TLS_INDEX);
	return p && p->task == xTaskGetCurrentTaskHandle() ? p : NULL;
}

static void IRAM_ATTR held_add(proc_t *p, QueueHandle_t q, bool rec)
{
	if (xQueueGetMutexHolder(q) != p->task)
		return;   /* a semaphore or a queue, not a mutex */
	for (int i = 0; i < p->nheld; i++)
		if (p->held[i] == q)
			return;
	if (p->nheld < MAX_HELD) {
		p->held[p->nheld] = q;
		p->held_rec[p->nheld] = rec;
		p->nheld++;
	} else {
		p->held_overflow = true;
	}
}

static void IRAM_ATTR held_drop(proc_t *p, QueueHandle_t q)
{
	if (xQueueGetMutexHolder(q) == p->task)
		return;   /* still held (recursive) */
	for (int i = 0; i < p->nheld; i++)
		if (p->held[i] == q) {
			p->nheld--;
			for (int k = i; k < p->nheld; k++) {
				p->held[k] = p->held[k + 1];
				p->held_rec[k] = p->held_rec[k + 1];
			}
			return;
		}
}

/* newest first; a recursive mutex as many times as it was taken */
static void release_held(proc_t *p)
{
	while (p->nheld > 0) {
		const int i = p->nheld - 1;
		const QueueHandle_t q = p->held[i];
		const bool rec = p->held_rec[i];
		for (int k = 0; k < 1000 && xQueueGetMutexHolder(q) == p->task; k++)
			if (rec)
				xSemaphoreGiveRecursive(q);
			else
				xSemaphoreGive(q);
		if (p->nheld > i && p->held[i] == q)
			p->nheld = i;   /* not dropped by the give (it was not ours any more) */
	}
}

BaseType_t __real_xQueueSemaphoreTake(QueueHandle_t q, TickType_t t);
BaseType_t __real_xQueueTakeMutexRecursive(QueueHandle_t q, TickType_t t);
BaseType_t __real_xQueueGenericSend(QueueHandle_t q, const void *item, TickType_t t, BaseType_t pos);
BaseType_t __real_xQueueGiveMutexRecursive(QueueHandle_t q);

BaseType_t IRAM_ATTR __wrap_xQueueSemaphoreTake(QueueHandle_t q, TickType_t t)
{
	const BaseType_t r = __real_xQueueSemaphoreTake(q, t);
	proc_t *p;
	if (r == pdPASS && (p = task_proc()))
		held_add(p, q, false);
	return r;
}

BaseType_t IRAM_ATTR __wrap_xQueueTakeMutexRecursive(QueueHandle_t q, TickType_t t)
{
	const BaseType_t r = __real_xQueueTakeMutexRecursive(q, t);
	proc_t *p;
	if (r == pdPASS && (p = task_proc()))
		held_add(p, q, true);
	return r;
}

BaseType_t IRAM_ATTR __wrap_xQueueGenericSend(QueueHandle_t q, const void *item, TickType_t t, BaseType_t pos)
{
	const BaseType_t r = __real_xQueueGenericSend(q, item, t, pos);
	proc_t *p;
	if ((p = task_proc()) && p->nheld)
		held_drop(p, q);
	return r;
}

BaseType_t IRAM_ATTR __wrap_xQueueGiveMutexRecursive(QueueHandle_t q)
{
	const BaseType_t r = __real_xQueueGiveMutexRecursive(q);
	proc_t *p;
	if ((p = task_proc()) && p->nheld)
		held_drop(p, q);
	return r;
}

/* the program in the foreground: the innermost one */
static proc_t *volatile s_fg;

static void break_task(void *arg)
{
	(void)arg;
	for (;;) {
		ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
		proc_t *p = s_fg;
		if (!p || !p->task)
			continue;
		if (p->kill_fault && !p->faulted) {
			/* its audio task crashed: the program ends, reported as crashed (the fault noted
			 * by redirect_audio); wherever it is, even inside a BIOS call */
			for (int i = 0; i < 200 && !p->faulted; i++) {
				vTaskSuspend(p->task);
				vTaskDelay(1);
				RvExcFrame *f = *(RvExcFrame **)p->task;
				/* in its own code if possible (a BIOS call may hold a lock); after 2 s anyway */
				if (in_image(p, f->mepc) || i == 199) {
					p->faulted = 1;
					f->mepc = (uint32_t)proc_fault_tramp;
					f->a0 = (uint32_t)p;
					f->a1 = stack_top(p);
				}
				vTaskResume(p->task);
				if (!p->faulted)
					vTaskDelay(pdMS_TO_TICKS(10));
			}
			continue;
		}
		if (!p->parent)
			continue;   /* the command interpreter itself (started by the BIOS) is not stopped */
		/* up to 2 s: catch it in its own code, not inside a BIOS call */
		p->break_req = true;
		bool done = false;
		for (int i = 0; i < 200 && !done && s_fg == p && !p->faulted; i++) {
			vTaskSuspend(p->task);
			vTaskDelay(1);   /* off its core for sure */
			RvExcFrame *f = *(RvExcFrame **)p->task;   /* pxTopOfStack: the saved context */
			if (in_image(p, f->mepc)) {
				redirect(p, f, 2);
				done = true;
			}
			vTaskResume(p->task);
			if (!done)
				vTaskDelay(pdMS_TO_TICKS(10));
		}
		if (!done && s_fg == p && !p->faulted) {
			p->break_req = false;
			con_puts("\n^Break - the program is waiting inside the BIOS; press a key or try again\n");
		}
	}
}

bool proc_break_pending(void)
{
	const proc_t *p = proc_current();
	return p && p->break_req;
}

static void audio_entry(void *arg)
{
	proc_t *p = arg;
	vTaskSetThreadLocalStoragePointer(NULL, TLS_INDEX, p);   /* proc_current() is the program */
	p->audio_fn(p->audio_arg);
	p->audio_done = true;
	for (;;)
		vTaskSuspend(NULL);   /* deleted by proc_audio_stop */
}

int proc_audio_start(void (*fn)(void *), void *arg, void **task)
{
	proc_t *p = proc_current();
	if (!p)
		return -P4DOS_EINVAL;
	if (p->audio_task)
		return -P4DOS_EBUSY;
	p->audio_stack = heap_caps_malloc(AUDIO_STACK, MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
	p->audio_tcb = heap_caps_calloc(1, sizeof(StaticTask_t), MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
	if (!p->audio_stack || !p->audio_tcb) {
		heap_caps_free(p->audio_stack);
		heap_caps_free(p->audio_tcb);
		p->audio_stack = NULL;
		p->audio_tcb = NULL;
		return -P4DOS_ENOMEM;
	}
	p->audio_fn = fn;
	p->audio_arg = arg;
	p->audio_done = false;
	p->audio_task = (TaskHandle_t)p->audio_tcb;   /* known before it runs (fault handlers) */
	if (!xTaskCreateStaticPinnedToCore(audio_entry, "audio", AUDIO_STACK / sizeof(StackType_t), p, AUDIO_PRIO,
	                                   (StackType_t *)p->audio_stack, p->audio_tcb, 1)) {
		p->audio_task = NULL;
		heap_caps_free(p->audio_stack);
		heap_caps_free(p->audio_tcb);
		p->audio_stack = NULL;
		p->audio_tcb = NULL;
		return -P4DOS_ENOMEM;
	}
	if (task)
		*task = (void *)p->audio_task;
	return 0;
}

/* *quit tells audio_fn to return; after 300 ms (a callback stuck in a loop) it is deleted anyway */
void proc_audio_stop(proc_t *p, volatile bool *quit)
{
	if (!p || !p->audio_task)
		return;
	if (quit)
		*quit = true;
	for (int i = 0; i < 300 && !p->audio_done && !p->kill_fault; i++)
		vTaskDelay(pdMS_TO_TICKS(1));
	vTaskDelete(p->audio_task);
	vTaskDelay(2);   /* off its core for sure before the stack goes */
	p->audio_task = NULL;
	heap_caps_free(p->audio_stack);
	heap_caps_free(p->audio_tcb);
	p->audio_stack = NULL;
	p->audio_tcb = NULL;
}

void proc_break(void)
{
	if (s_break_task && s_fg)
		xTaskNotifyGive(s_break_task);
}

static void proc_task(void *arg)
{
	proc_t *p = arg;
	vTaskSetThreadLocalStoragePointer(NULL, TLS_INDEX, p);
	const int code = p->entry(&bios_api, p->argc, p->argv);
	proc_exit(code);
}

void proc_exit(int code)
{
	proc_t *p = proc_current();
	if (!p) {
		ESP_LOGE(TAG, "exit() outside a program");
		for (;;)
			vTaskDelay(portMAX_DELAY);
	}
	p->exit_code = code;
	xSemaphoreGive(p->done);
	vTaskSuspend(NULL);
	for (;;)
		vTaskDelay(portMAX_DELAY);
}

static bool has_ext(const char *name)
{
	const char *base = name;
	for (const char *c = name; *c; c++)
		if (*c == '\\' || *c == '/' || *c == ':')
			base = c + 1;
	return strchr(base, '.') != NULL;
}

/* Finds the program: as given, with .ELF added, then along PATH if it has no directory. */
static int find_program(const char *path, char *out, uint32_t max)
{
	p4dos_stat_t st = { .size = sizeof(st) };
	char cand[300];
	const bool ext = has_ext(path);
	const bool plain = !strpbrk(path, "\\/:");

	for (int pass = 0; pass < 2; pass++) {
		snprintf(cand, sizeof(cand), pass ? "%s.ELF" : "%s", path);
		if (pass && ext)
			break;
		if (api_stat(cand, &st) == 0 && !(st.attr & P4DOS_ATTR_DIR))
			return dosfs_full(cand, out, max);
	}
	if (!plain)
		return -P4DOS_ENOENT;
	const char *pe = env_get("PATH");
	while (pe && *pe) {
		const char *e = strchr(pe, ';');
		const int n = e ? e - pe : (int)strlen(pe);
		if (n > 0 && n < 200) {
			for (int pass = 0; pass < 2; pass++) {
				if (pass && ext)
					break;
				snprintf(cand, sizeof(cand), "%.*s%s%s%s", n, pe, pe[n - 1] == '\\' ? "" : "\\", path,
				         pass ? ".ELF" : "");
				if (api_stat(cand, &st) == 0 && !(st.attr & P4DOS_ATTR_DIR))
					return dosfs_full(cand, out, max);
			}
		}
		pe = e ? e + 1 : NULL;
	}
	return -P4DOS_ENOENT;
}

int proc_exec(const char *path, int argc, char **argv)
{
	char full[300];
	int r = find_program(path, full, sizeof(full));
	if (r < 0)
		return r;
	if (argc < 0 || argc > MAX_ARGS)
		return -P4DOS_E2BIG;

	uint8_t *file;
	uint32_t fsize;
	r = dosfs_read_file(full, &file, &fsize);
	if (r < 0)
		return r;

	proc_t *p = heap_caps_calloc(1, sizeof(proc_t), MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
	if (!p) {
		heap_caps_free(file);
		return -P4DOS_ENOMEM;
	}
	p->parent = proc_current();
	for (int i = 0; i < 3; i++)   /* inherited, as in DOS */
		p->std[i] = p->parent ? p->parent->std[i] : P4DOS_STD_CON;
	const char *base = full;
	for (const char *c = full; *c; c++)
		if (*c == '\\')
			base = c + 1;
	snprintf(p->name, sizeof(p->name), "%.15s", base);

	p4dos_prog_note_t note;
	r = load_elf(file, fsize, p, &note);
	heap_caps_free(file);
	if (r < 0) {
		heap_caps_free(p);
		return r;
	}

	/* argv: argv[0] is the full path, then the caller's argv[1..] */
	size_t bytes = strlen(full) + 1;
	for (int i = 1; i < argc; i++)
		bytes += strlen(argv[i]) + 1;
	const int n = argc > 0 ? argc : 1;
	p->argblock = heap_caps_malloc((n + 1) * sizeof(char *) + bytes, MALLOC_CAP_SPIRAM);
	p->stack = NULL;
	uint32_t stack = note.stack_size ? note.stack_size : DEFAULT_STACK;
	if (stack < 8192)
		stack = 8192;
	if (stack > MAX_STACK)
		stack = MAX_STACK;
	stack = (stack + 15) & ~15u;
	p->stack_size = stack;
	/* stacks up to 32 KB in internal RAM when there is room, bigger ones in PSRAM */
	if (stack <= 32 * 1024 && heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL) > stack + 32 * 1024)
		p->stack = heap_caps_aligned_alloc(16, STACK_PAD + stack, MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
	if (!p->stack)
		p->stack = heap_caps_aligned_alloc(16, STACK_PAD + stack, MALLOC_CAP_SPIRAM);
	p->tcb = heap_caps_calloc(1, sizeof(StaticTask_t), MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
	p->done = xSemaphoreCreateBinary();
	if (!p->argblock || !p->stack || !p->tcb || !p->done) {
		r = -P4DOS_ENOMEM;
		goto out;
	}
	char **av = (char **)p->argblock;
	char *s = p->argblock + (n + 1) * sizeof(char *);
	av[0] = s;
	strcpy(s, full);
	s += strlen(full) + 1;
	for (int i = 1; i < argc; i++) {
		av[i] = s;
		strcpy(s, argv[i]);
		s += strlen(argv[i]) + 1;
	}
	av[n] = NULL;
	p->argc = n;
	p->argv = av;

	/* programs run on core 1, at the caller's priority */
	const UBaseType_t prio = uxTaskPriorityGet(NULL);
	/* the handle of a static task is its TCB: known before the task starts, which on core 1 can be
	 * before xTaskCreateStatic returns here (the fault handlers check it) */
	p->task = (TaskHandle_t)p->tcb;
	if (!xTaskCreateStaticPinnedToCore(proc_task, p->name, stack, p, prio, (StackType_t *)(p->stack + STACK_PAD), p->tcb, 1)) {
		r = -P4DOS_ENOMEM;
		goto out;
	}
	proc_t *const outer = s_fg;
	s_fg = p;
	xSemaphoreTake(p->done, portMAX_DELAY);
	s_fg = outer;
	vTaskDelete(p->task);
	r = p->exit_code;
	if (r < 0)
		r = 255;   /* exit codes are 0-255; negative values are reserved for errors */
	r &= 0xFF;

out:
	/* graphics and sound first: voices may be playing the program's memory */
	gfx_proc_end(p);
	snd_proc_end(p);
	sock_proc_end(p);
	midi_proc_end(p);
	free_all(p);
	dosfs_close_owned(p);
	if (p->done) vSemaphoreDelete(p->done);
	heap_caps_free(p->tcb);
	heap_caps_free(p->stack);
	heap_caps_free(p->argblock);
	heap_caps_free(p->image);
	heap_caps_free(p);
	return r;
}
