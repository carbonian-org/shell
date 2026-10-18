// The palette: see palette.h.
#include "palette.h"

#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "carbonian-palette.h"

static const uint32_t builtin_ansi[16] = CARBONIAN_ANSI_PALETTE;
static const uint32_t builtin_tones[10] = CARBONIAN_TONES;

struct carbonian_palette pal;

static void builtin(struct carbonian_palette *p) {
	memcpy(p->ansi, builtin_ansi, sizeof p->ansi);
	uint32_t *t[] = {&p->surface, &p->surface_2, &p->line, &p->idle_bg, &p->idle_fg,
		&p->ramp_1, &p->ramp_2, &p->ramp_3, &p->second_1, &p->second_2};
	for (int i = 0; i < 10; i++) *t[i] = builtin_tones[i];
}

bool palette_load(void) {
	struct carbonian_palette p;
	builtin(&p);
	FILE *f = fopen(PALETTE_FILE, "r");
	if (f != NULL) {
		static const struct { const char *key; size_t off; } tones[] = {
			{"surface", offsetof(struct carbonian_palette, surface)},
			{"surface_2", offsetof(struct carbonian_palette, surface_2)},
			{"line", offsetof(struct carbonian_palette, line)},
			{"idle_bg", offsetof(struct carbonian_palette, idle_bg)},
			{"idle_fg", offsetof(struct carbonian_palette, idle_fg)},
			{"ramp_1", offsetof(struct carbonian_palette, ramp_1)},
			{"ramp_2", offsetof(struct carbonian_palette, ramp_2)},
			{"ramp_3", offsetof(struct carbonian_palette, ramp_3)},
			{"second_1", offsetof(struct carbonian_palette, second_1)},
			{"second_2", offsetof(struct carbonian_palette, second_2)},
		};
		char line[128], key[64], value[64];
		while (fgets(line, sizeof line, f)) {
			if (line[0] == '#' || sscanf(line, "%63[^=]=%63s", key, value) != 2 || value[0] != '#') continue;
			char *end;
			unsigned long v = strtoul(value + 1, &end, 16);
			if (end - (value + 1) != 6) continue;
			int n;
			if (sscanf(key, "color%d", &n) == 1 && n >= 0 && n < 16) {
				p.ansi[n] = (uint32_t)v;
				continue;
			}
			for (size_t i = 0; i < sizeof tones / sizeof tones[0]; i++) {
				if (strcmp(key, tones[i].key) == 0) *(uint32_t *)((char *)&p + tones[i].off) = (uint32_t)v;
			}
		}
		fclose(f);
	}
	bool changed = memcmp(&p, &pal, sizeof p) != 0;
	pal = p;
	return changed;
}

void palette_rgba(uint32_t rgb, float out[4]) {
	out[0] = ((rgb >> 16) & 0xff) / 255.0f;
	out[1] = ((rgb >> 8) & 0xff) / 255.0f;
	out[2] = (rgb & 0xff) / 255.0f;
	out[3] = 1;
}
