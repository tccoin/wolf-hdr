#include "../../../docker/native-hid-overlay.c"
#include <assert.h>

int main(void) {
  uint8_t report[64];
  memset(report, 0x5a, sizeof(report));
  report[0] = 1;
  uint8_t original[64];
  memcpy(original, report, sizeof(report));
  neutralize(report);
  assert(neutral_controls(report));
  for (int i = 0; i < 64; i++) {
    if ((i >= 1 && i <= 6) || (i >= 8 && i <= 10) || (i >= 16 && i <= 21) || i == 33 || i == 37)
      continue;
    assert(report[i] == original[i]);
  }
  assert(report[10] == (original[10] & ~7));
  assert(report[33] == (original[33] | 128));
  assert(report[37] == (original[37] | 128));
  for (int i = 16; i < 22; i++)
    assert(report[i] == 0);
  uint8_t neutral[64];
  memcpy(neutral, report, sizeof(report));
  for (int i = 1; i <= 4; i++) {
    memcpy(report, neutral, sizeof(report));
    report[i] = 111;
    assert(!neutral_controls(report));
    report[i] = 145;
    assert(!neutral_controls(report));
  }
  for (int i = 5; i <= 6; i++) {
    memcpy(report, neutral, sizeof(report));
    report[i] = 9;
    assert(!neutral_controls(report));
  }
  for (int i = 8; i <= 10; i++) {
    memcpy(report, neutral, sizeof(report));
    report[i] = 1;
    assert(!neutral_controls(report));
  }
  puts("PASS: neutral controls, release thresholds, and unchanged report metadata");
  return 0;
}
