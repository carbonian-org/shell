// Skeleton of the C unit tests: pure functions only, no compositor, no wlroots. Copy this file, include the
// header of the function under test (static inline ones work as they are) and add the file to the list in
// tests/meson.build. Run: meson setup build-t -Dtests=true && meson test -C build-t unit
#include <math.h>
#include <stdio.h>
#include "../../src/anim.h"

float anim_factor = 1.0f;   // the globals the header declares extern are defined by the test
bool anim_reduced = false;

static int failures;
#define CHECK(cond) do { if (!(cond)) { printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); failures++; } } while (0)

int main(void) {
	anim_factor = 1.0f;
	CHECK(fabsf(anim_t(100, 200) - 0.5f) < 1e-6f);
	anim_factor = 0.5f;                       // fast: twice as quick
	CHECK(fabsf(anim_t(100, 200) - 1.0f) < 1e-6f);
	anim_factor = 0;                          // off: past the end at once
	CHECK(anim_t(0, 200) >= 1.0f);
	return failures ? 1 : 0;
}
