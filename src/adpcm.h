// Speech at a quarter of its size (IMA ADPCM), for a weak Wi-Fi. Each piece stands by itself: where the wave is (2 bytes), how large its steps are
// (1), 0, then half a byte for each sample. The computer packs it: pack() in host/knob_assistant.py.
#pragma once
#include <stddef.h>
#include <stdint.h>

inline size_t adpcmUnpack(const uint8_t *in, size_t length, int16_t *out, size_t room) {  // how many samples it was
  static const int16_t STEPS[89] = {7, 8, 9, 10, 11, 12, 13, 14, 16, 17, 19, 21, 23, 25, 28, 31, 34, 37, 41, 45, 50, 55, 60, 66, 73, 80, 88, 97, 107, 118, 130, 143, 157, 173, 190, 209, 230, 253, 279, 307, 337, 371, 408, 449, 494, 544, 598, 658, 724, 796, 876, 963, 1060, 1166, 1282, 1411, 1552, 1707, 1878, 2066, 2272, 2499, 2749, 3024, 3327, 3660, 4026, 4428, 4871, 5358, 5894, 6484, 7132, 7845, 8630, 9493, 10442, 11487, 12635, 13899, 15289, 16818, 18500, 20350, 22385, 24623, 27086, 29794, 32767};
  static const int8_t MOVES[8] = {-1, -1, -1, -1, 2, 4, 6, 8};
  if (length < 4 || in[2] > 88) return 0;
  int at = (int16_t)(in[0] | in[1] << 8), step = in[2];
  size_t n = 0;
  for (size_t i = 8; i < length * 2 && n < room; i++) {
    const int code = i & 1 ? in[i / 2] >> 4 : in[i / 2] & 15, s = STEPS[step];
    const int by = (s >> 3) + (code & 1 ? s >> 2 : 0) + (code & 2 ? s >> 1 : 0) + (code & 4 ? s : 0);
    at += code & 8 ? -by : by;
    at = at > 32767 ? 32767 : at < -32768 ? -32768 : at;
    step += MOVES[code & 7];
    step = step < 0 ? 0 : step > 88 ? 88 : step;
    out[n++] = at;
  }
  return n;
}
